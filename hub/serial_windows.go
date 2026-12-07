//go:build windows

package main

import (
	"strings"
	"syscall"
	"time"
	"unsafe"
)

var (
	kernel32         = syscall.NewLazyDLL("kernel32.dll")
	procCreateFile   = kernel32.NewProc("CreateFileW")
	procReadFile     = kernel32.NewProc("ReadFile")
	procWriteFile    = kernel32.NewProc("WriteFile")
	procCloseHandle  = kernel32.NewProc("CloseHandle")
	procSetCommState = kernel32.NewProc("SetCommState")
	procSetTimeouts  = kernel32.NewProc("SetCommTimeouts")
	procBuildDCB     = kernel32.NewProc("BuildCommDCBW")
	procEscape       = kernel32.NewProc("EscapeCommFunction")
	advapi32         = syscall.NewLazyDLL("advapi32.dll")
	procRegOpen      = advapi32.NewProc("RegOpenKeyExW")
	procRegEnumVal   = advapi32.NewProc("RegEnumValueW")
	procRegEnumKey   = advapi32.NewProc("RegEnumKeyExW")
	procRegClose     = advapi32.NewProc("RegCloseKey")
)

func listPorts() []string {
	names := map[string]bool{}
	for _, p := range regValues(`HARDWARE\DEVICEMAP\SERIALCOMM`) {
		if strings.HasPrefix(strings.ToUpper(p), "COM") {
			names[p] = true
		}
	}
	for _, p := range ch343Ports() {
		names[p] = true
	}
	out := make([]string, 0, len(names))
	for p := range names {
		out = append(out, p)
	}
	return out
}

func preferredPort(ports []string) string {
	want := map[string]bool{}
	for _, p := range ch343Ports() {
		want[strings.ToUpper(p)] = true
	}
	for _, p := range ports {
		if want[strings.ToUpper(p)] {
			return p
		}
	}
	if len(ports) == 1 {
		return ports[0]
	}
	return ""
}

func ch343Ports() []string {
	var out []string
	root := `SYSTEM\CurrentControlSet\Enum\USB\VID_1A86&PID_55D3`
	h := openKey(root)
	if h == 0 {
		return nil
	}
	defer procRegClose.Call(h)
	for i := 0; ; i++ {
		var name [256]uint16
		n := uint32(len(name))
		r, _, _ := procRegEnumKey.Call(h, uintptr(i), uintptr(unsafe.Pointer(&name[0])), uintptr(unsafe.Pointer(&n)), 0, 0, 0, 0)
		if r != 0 {
			break
		}
		sub := syscall.UTF16ToString(name[:])
		ph := openKey(root + `\` + sub + `\Device Parameters`)
		if ph == 0 {
			continue
		}
		if port := regString(ph, "PortName"); strings.HasPrefix(strings.ToUpper(port), "COM") {
			out = append(out, port)
		}
		procRegClose.Call(ph)
	}
	return out
}

func openKey(path string) uintptr {
	var h uintptr
	p, _ := syscall.UTF16PtrFromString(path)
	r, _, _ := procRegOpen.Call(0x80000002, uintptr(unsafe.Pointer(p)), 0, 0x20019, uintptr(unsafe.Pointer(&h)))
	if r != 0 {
		return 0
	}
	return h
}

func regValues(path string) []string {
	h := openKey(path)
	if h == 0 {
		return nil
	}
	defer procRegClose.Call(h)
	var out []string
	for i := 0; ; i++ {
		var name [256]uint16
		var data [256]uint16
		nn := uint32(len(name))
		nd := uint32(len(data) * 2)
		var typ uint32
		r, _, _ := procRegEnumVal.Call(h, uintptr(i), uintptr(unsafe.Pointer(&name[0])), uintptr(unsafe.Pointer(&nn)), 0, uintptr(unsafe.Pointer(&typ)), uintptr(unsafe.Pointer(&data[0])), uintptr(unsafe.Pointer(&nd)))
		if r != 0 {
			break
		}
		if typ == 1 {
			out = append(out, syscall.UTF16ToString(data[:]))
		}
	}
	return out
}

func regString(h uintptr, value string) string {
	var data [256]uint16
	nd := uint32(len(data) * 2)
	var typ uint32
	vp, _ := syscall.UTF16PtrFromString(value)
	r, _, _ := advapi32.NewProc("RegQueryValueExW").Call(h, uintptr(unsafe.Pointer(vp)), 0, uintptr(unsafe.Pointer(&typ)), uintptr(unsafe.Pointer(&data[0])), uintptr(unsafe.Pointer(&nd)))
	if r != 0 || typ != 1 {
		return ""
	}
	return syscall.UTF16ToString(data[:])
}

func identifyPort(port string) (Device, string, error) {
	if port == "" {
		return Device{}, "", errString("no COM port")
	}
	path := `\\.\` + port
	p, _ := syscall.UTF16PtrFromString(path)
	h, _, err := procCreateFile.Call(uintptr(unsafe.Pointer(p)), 0xC0000000, 0, 0, 3, 0, 0)
	if h == 0 || h == ^uintptr(0) {
		return Device{}, "", err
	}
	defer procCloseHandle.Call(h)
	var dcb [28]byte
	*(*uint32)(unsafe.Pointer(&dcb[0])) = 28
	mode, _ := syscall.UTF16PtrFromString("baud=115200 parity=N data=8 stop=1")
	procBuildDCB.Call(uintptr(unsafe.Pointer(mode)), uintptr(unsafe.Pointer(&dcb[0])))
	procSetCommState.Call(h, uintptr(unsafe.Pointer(&dcb[0])))
	to := [5]uint32{50, 0, 200, 0, 500}
	procSetTimeouts.Call(h, uintptr(unsafe.Pointer(&to[0])))
	var raw strings.Builder
	writeCOM(h, "KNOBAPP?\r\n")
	deadline := time.Now().Add(5 * time.Second)
	asked := false
	for time.Now().Before(deadline) {
		buf := make([]byte, 512)
		var n uint32
		procReadFile.Call(h, uintptr(unsafe.Pointer(&buf[0])), uintptr(len(buf)), uintptr(unsafe.Pointer(&n)), 0)
		if n > 0 {
			raw.Write(buf[:n])
			if dev, ok := ParseBanner(raw.String()); ok {
				return dev, raw.String(), nil
			}
		}
		if !asked && time.Since(deadline.Add(-5*time.Second)) > 1500*time.Millisecond {
			writeCOM(h, "KNOBAPP?\r\n")
			asked = true
		}
	}
	return Device{}, raw.String(), errString("no KNOBAPP banner (hold BOOT and tap reset if the port is busy)")
}

func writeCOM(h uintptr, s string) {
	b := []byte(s)
	var n uint32
	procWriteFile.Call(h, uintptr(unsafe.Pointer(&b[0])), uintptr(len(b)), uintptr(unsafe.Pointer(&n)), 0)
}
