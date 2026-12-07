//go:build windows

package main

import (
	"fmt"
	"path/filepath"
	"strings"
	"sync"
	"syscall"
	"unsafe"
)

const (
	wsOverlapped  = 0x00CF0000
	wsVisible     = 0x10000000
	wsChild       = 0x40000000
	wsVScroll     = 0x00200000
	wsTabStop     = 0x00010000
	esMultiline   = 0x0004
	esAutoVScroll = 0x0040
	esReadOnly    = 0x0800
	cbsDropDown   = 0x0002
	lbsNotify     = 0x0001

	idPort     = 101
	idRefresh  = 102
	idIdentify = 103
	idURL      = 104
	idLoadURL  = 105
	idLoadFile = 106
	idList     = 107
	idInstall  = 108
	idProgress = 109
	idLog      = 110
	idFactory  = 111
	idDesc     = 112

	wmDestroy = 0x0002
	wmClose   = 0x0010
	wmCommand = 0x0111
	wmTimer   = 0x0113
	pbmSetPos = 0x0402
	lbReset   = 0x0184
	lbAdd     = 0x0180
	lbGetSel  = 0x0188
	emSetSel  = 0x00B1
	defaultManifest = "https://github.com/kylekanderka/knob-hub/releases/latest/download/manifest.json"
)

var (
	user32        = syscall.NewLazyDLL("user32.dll")
	gdi32         = syscall.NewLazyDLL("gdi32.dll")
	comctl32      = syscall.NewLazyDLL("comctl32.dll")
	comdlg32      = syscall.NewLazyDLL("comdlg32.dll")
	pRegister     = user32.NewProc("RegisterClassExW")
	pCreate       = user32.NewProc("CreateWindowExW")
	pDefWnd       = user32.NewProc("DefWindowProcW")
	pGetMessage   = user32.NewProc("GetMessageW")
	pTranslate    = user32.NewProc("TranslateMessage")
	pDispatch     = user32.NewProc("DispatchMessageW")
	pPostQuit     = user32.NewProc("PostQuitMessage")
	pSetText      = user32.NewProc("SetWindowTextW")
	pGetText      = user32.NewProc("GetWindowTextW")
	pSend         = user32.NewProc("SendMessageW")
	pMsgBox       = user32.NewProc("MessageBoxW")
	pSetTimer     = user32.NewProc("SetTimer")
	pGetModule    = kernel32.NewProc("GetModuleHandleW")
	pInitCC       = comctl32.NewProc("InitCommonControlsEx")
	pGetOpen      = comdlg32.NewProc("GetOpenFileNameW")
	hwndPort      uintptr
	hwndURL       uintptr
	hwndList      uintptr
	hwndLog       uintptr
	hwndProg      uintptr
	hwndDesc      uintptr
	mainWnd       uintptr
)

type hubState struct {
	mu        sync.Mutex
	logText   string
	progress  int
	ports     []string
	programs  []Program
	manifest  Manifest
	haveMan   bool
	device    Device
	busy      bool
	listStamp string
}

var state hubState

func (s *hubState) log(line string) {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.logText != "" {
		s.logText += "\r\n"
	}
	s.logText += line
	if len(s.logText) > 20000 {
		s.logText = s.logText[len(s.logText)-16000:]
	}
}

func uiLog(line string) { state.log(line) }

func main() {
	var icc struct{ size, icc uint32 }
	icc.size = 8
	icc.icc = 0x20
	pInitCC.Call(uintptr(unsafe.Pointer(&icc)))
	hinst, _, _ := pGetModule.Call(0)
	className := utf16("KnobHubWindow")
	var wc struct {
		size      uint32
		style     uint32
		wndProc   uintptr
		clsExtra  int32
		wndExtra  int32
		instance  uintptr
		icon      uintptr
		cursor    uintptr
		brush     uintptr
		menu      uintptr
		className *uint16
		iconSm    uintptr
	}
	wc.size = uint32(unsafe.Sizeof(wc))
	wc.wndProc = syscall.NewCallback(wndProc)
	wc.instance = hinst
	wc.brush = 5
	wc.className = className
	pRegister.Call(uintptr(unsafe.Pointer(&wc)))
	title := utf16("Knob Hub")
	mainWnd, _, _ = pCreate.Call(0, uintptr(unsafe.Pointer(className)), uintptr(unsafe.Pointer(title)),
		wsOverlapped|wsVisible, 80, 60, 820, 700, 0, 0, hinst, 0)
	pSetTimer.Call(mainWnd, 1, 150, 0)
	fillPorts()
	setText(hwndURL, defaultManifest)
	uiLog("Knob Hub. NVS at 0x11000 is left untouched by Install.")
	var msg struct {
		hwnd    uintptr
		message uint32
		wparam  uintptr
		lparam  uintptr
		time    uint32
		ptX     int32
		ptY     int32
		_       uint32
	}
	for {
		r, _, _ := pGetMessage.Call(uintptr(unsafe.Pointer(&msg)), 0, 0, 0)
		if r == 0 || int32(r) == -1 {
			break
		}
		pTranslate.Call(uintptr(unsafe.Pointer(&msg)))
		pDispatch.Call(uintptr(unsafe.Pointer(&msg)))
	}
}

func wndProc(hwnd uintptr, msg uint32, wparam, lparam uintptr) uintptr {
	switch msg {
	case 0x0001:
		makeControls(hwnd)
		return 0
	case wmTimer:
		paintState()
		return 0
	case wmCommand:
		onCommand(int(wparam & 0xFFFF))
		return 0
	case wmClose:
		user32.NewProc("DestroyWindow").Call(hwnd)
		return 0
	case wmDestroy:
		pPostQuit.Call(0)
		return 0
	default:
		r, _, _ := pDefWnd.Call(hwnd, uintptr(msg), wparam, lparam)
		return r
	}
}

func makeControls(parent uintptr) {
	label(parent, "Port", 16, 16, 40, 20)
	hwndPort = control(parent, "COMBOBOX", "", 16, 36, 180, 200, idPort, wsChild|wsVisible|wsVScroll|cbsDropDown|wsTabStop)
	button(parent, "Refresh", 208, 34, 90, 26, idRefresh)
	button(parent, "Identify", 306, 34, 90, 26, idIdentify)
	label(parent, "Manifest URL or local file", 16, 70, 260, 20)
	hwndURL = control(parent, "EDIT", "", 16, 92, 500, 24, idURL, wsChild|wsVisible|wsTabStop|0x0080)
	button(parent, "Load URL", 526, 90, 90, 26, idLoadURL)
	button(parent, "Load file", 624, 90, 90, 26, idLoadFile)
	hwndList = control(parent, "LISTBOX", "", 16, 128, 760, 160, idList, wsChild|wsVisible|wsVScroll|lbsNotify|wsTabStop|0x0080)
	hwndDesc = label(parent, "", 16, 296, 760, 36)
	button(parent, "Install / Update", 16, 336, 160, 30, idInstall)
	button(parent, "Restore factory image...", 190, 336, 200, 30, idFactory)
	hwndProg = control(parent, "msctls_progress32", "", 16, 376, 760, 22, idProgress, wsChild|wsVisible)
	pSend.Call(hwndProg, 0x0401, 0, 100<<16) // PBM_SETRANGE
	hwndLog = control(parent, "EDIT", "", 16, 408, 760, 220, idLog, wsChild|wsVisible|wsVScroll|esMultiline|esAutoVScroll|esReadOnly|0x0080)
}

func label(parent uintptr, text string, x, y, w, h int) uintptr {
	return control(parent, "STATIC", text, x, y, w, h, 0, wsChild|wsVisible)
}

func button(parent uintptr, text string, x, y, w, h, id int) uintptr {
	return control(parent, "BUTTON", text, x, y, w, h, id, wsChild|wsVisible|wsTabStop)
}

func control(parent uintptr, class, text string, x, y, w, h, id int, style uintptr) uintptr {
	c := utf16(class)
	t := utf16(text)
	hinst, _, _ := pGetModule.Call(0)
	hwnd, _, _ := pCreate.Call(0, uintptr(unsafe.Pointer(c)), uintptr(unsafe.Pointer(t)), style,
		uintptr(x), uintptr(y), uintptr(w), uintptr(h), parent, uintptr(id), hinst, 0)
	return hwnd
}

func onCommand(id int) {
	switch id {
	case idRefresh:
		fillPorts()
	case idIdentify:
		go doIdentify()
	case idLoadURL:
		go doLoad(getText(hwndURL), "")
	case idLoadFile:
		if p := openFile("Manifest\x00manifest.json;*.json\x00All\x00*.*\x00\x00", "Open manifest"); p != "" {
			setText(hwndURL, p)
			go doLoad("", p)
		}
	case idInstall:
		go doInstall()
	case idFactory:
		if p := openFile("Flash image\x00*.bin\x00All\x00*.*\x00\x00", "Factory image"); p != "" {
			if ask("Restore factory", "Writing this file at address 0 overwrites the whole image it contains. If it covers 0x11000, saved Wi-Fi and settings are erased. Continue?") {
				go doFactory(p)
			}
		}
	}
}

func fillPorts() {
	ports := listPorts()
	state.mu.Lock()
	state.ports = ports
	state.mu.Unlock()
	pSend.Call(hwndPort, 0x014B, 0, 0) // CB_RESETCONTENT
	pref := preferredPort(ports)
	sel := -1
	for i, p := range ports {
		add := utf16(p)
		pSend.Call(hwndPort, 0x0143, 0, uintptr(unsafe.Pointer(add)))
		if strings.EqualFold(p, pref) {
			sel = i
		}
	}
	if sel >= 0 {
		pSend.Call(hwndPort, 0x014E, uintptr(sel), 0) // CB_SETCURSEL
	}
	if pref != "" {
		uiLog("CH343 port " + pref)
	} else if len(ports) == 0 {
		uiLog("No COM port yet. Plug in the CH343 (VID 1A86 PID 55D3) and Refresh.")
	}
}

func doIdentify() {
	if !begin() {
		return
	}
	defer endBusy()
	port := currentPort()
	uiLog("Identify " + port)
	dev, raw, err := identifyPort(port)
	if err != nil {
		uiLog(err.Error())
		if raw != "" {
			uiLog(trimLog(raw))
		}
		return
	}
	state.mu.Lock()
	state.device = dev
	state.mu.Unlock()
	uiLog(fmt.Sprintf("Running %s %s layout %d slot %s", dev.ID, dev.Version, dev.Layout, dev.Slot))
}

func doLoad(url, file string) {
	if !begin() {
		return
	}
	defer endBusy()
	var data []byte
	var base string
	var err error
	if file != "" {
		data, err = readAll(file)
		base = filepath.Dir(file)
	} else {
		dest := filepath.Join(cacheDir(), "manifest.json")
		err = fetchTo(url, dest, uiLog)
		if err == nil {
			data, err = readAll(dest)
		}
		base = url
	}
	if err != nil {
		uiLog(err.Error())
		return
	}
	man, err := LoadManifest(data)
	if err != nil {
		uiLog(err.Error())
		return
	}
	man.base = base
	state.mu.Lock()
	state.manifest = man
	state.programs = man.Programs
	state.haveMan = true
	state.listStamp = ""
	state.mu.Unlock()
	uiLog(fmt.Sprintf("Manifest has %d program(s), layout %d", len(man.Programs), man.LayoutVersion))
}

func doInstall() {
	if !begin() {
		return
	}
	defer endBusy()
	state.mu.Lock()
	if !state.haveMan || len(state.programs) == 0 {
		state.mu.Unlock()
		uiLog("Load a manifest first.")
		return
	}
	idx := selected()
	if idx < 0 || idx >= len(state.programs) {
		idx = 0
	}
	prog := state.programs[idx]
	man := state.manifest
	dev := state.device
	state.mu.Unlock()
	port := currentPort()
	if port == "" {
		uiLog("Choose a COM port.")
		return
	}
	setProgress(5)
	err := Install(port, dev, man, prog, uiLog, setProgress)
	if err != nil {
		uiLog("Install failed: " + err.Error())
		return
	}
	uiLog("Done. Identifying the board that just reset...")
	dev, _, err = identifyPort(port)
	if err == nil {
		state.mu.Lock()
		state.device = dev
		state.listStamp = ""
		state.mu.Unlock()
		uiLog(fmt.Sprintf("Now running %s %s", dev.ID, dev.Version))
	} else {
		uiLog("Reset sent. Identify again in a few seconds if the banner was missed.")
	}
}

func doFactory(path string) {
	if !begin() {
		return
	}
	defer endBusy()
	port := currentPort()
	if err := RestoreFactory(port, path, uiLog, setProgress); err != nil {
		uiLog("Factory restore failed: " + err.Error())
		return
	}
	uiLog("Factory image written.")
}

func begin() bool {
	state.mu.Lock()
	defer state.mu.Unlock()
	if state.busy {
		return false
	}
	state.busy = true
	return true
}

func endBusy() {
	state.mu.Lock()
	state.busy = false
	state.mu.Unlock()
}

func setProgress(n int) {
	state.mu.Lock()
	state.progress = n
	state.mu.Unlock()
}

func paintState() {
	state.mu.Lock()
	text := state.logText
	prog := state.progress
	programs := append([]Program(nil), state.programs...)
	dev := state.device
	stamp := fmt.Sprintf("%s|%d|%s", dev.ID, dev.Layout, dev.Version)
	for _, p := range programs {
		stamp += "|" + p.ID + p.Version
	}
	prev := state.listStamp
	if stamp != prev {
		state.listStamp = stamp
	}
	state.mu.Unlock()
	setText(hwndLog, text)
	pSend.Call(hwndLog, emSetSel, ^uintptr(0), ^uintptr(0))
	pSend.Call(hwndProg, pbmSetPos, uintptr(prog), 0)
	if stamp != prev && hwndList != 0 {
		pSend.Call(hwndList, lbReset, 0, 0)
		for _, p := range programs {
			line := fmt.Sprintf("%s   %s   %s", p.Name, p.Version, ProgramStatus(dev, p))
			u := utf16(line)
			pSend.Call(hwndList, lbAdd, 0, uintptr(unsafe.Pointer(u)))
		}
		if len(programs) > 0 {
			setText(hwndDesc, programs[0].Description)
		}
	}
}

func selected() int {
	r, _, _ := pSend.Call(hwndList, lbGetSel, 0, 0)
	if int32(r) < 0 {
		return 0
	}
	return int(r)
}

func currentPort() string {
	return getText(hwndPort)
}

func getText(hwnd uintptr) string {
	buf := make([]uint16, 512)
	pGetText.Call(hwnd, uintptr(unsafe.Pointer(&buf[0])), uintptr(len(buf)))
	return syscall.UTF16ToString(buf)
}

func setText(hwnd uintptr, text string) {
	p := utf16(text)
	pSetText.Call(hwnd, uintptr(unsafe.Pointer(p)))
}

func utf16(s string) *uint16 {
	p, _ := syscall.UTF16PtrFromString(s)
	return p
}

func ask(title, text string) bool {
	t := utf16(title)
	b := utf16(text)
	r, _, _ := pMsgBox.Call(mainWnd, uintptr(unsafe.Pointer(b)), uintptr(unsafe.Pointer(t)), 0x00000034) // YESNO + ICONWARNING
	return r == 6
}

func openFile(filter, title string) string {
	buf := make([]uint16, 32768)
	var ofn ofnW
	ofn.size = uint32(unsafe.Sizeof(ofn))
	ofn.owner = mainWnd
	ofn.filter = utf16(filter)
	ofn.file = &buf[0]
	ofn.maxFile = uint32(len(buf))
	ofn.title = utf16(title)
	ofn.flags = 0x00001000 | 0x00000800 | 0x00080000
	r, _, _ := pGetOpen.Call(uintptr(unsafe.Pointer(&ofn)))
	if r == 0 {
		return ""
	}
	return syscall.UTF16ToString(buf)
}

type ofnW struct {
	size       uint32
	owner      uintptr
	instance   uintptr
	filter     *uint16
	custom     *uint16
	maxCustom  uint32
	filterIdx  uint32
	file       *uint16
	maxFile    uint32
	fileTitle  *uint16
	maxTitle   uint32
	initial    *uint16
	title      *uint16
	flags      uint32
	fileOff    uint16
	fileExt    uint16
	defExt     *uint16
	cust       uintptr
	hook       uintptr
	template   *uint16
	reserved   uintptr
	dwReserved uint32
	flagsEx    uint32
}

func readAll(path string) ([]byte, error) {
	return syscallRead(path)
}

func trimLog(s string) string {
	if len(s) > 400 {
		return s[len(s)-400:]
	}
	return s
}
