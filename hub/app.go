package main

import (
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"time"
)

func pythonCommand() (string, error) {
	if p, err := bundledPython(); err == nil && p != "" {
		return p, nil
	}
	for _, name := range []string{"python", "python3"} {
		if p, err := look(name); err == nil {
			return p, nil
		}
	}
	return "", fmt.Errorf("no esptool runtime (this build has no embedded Python and python is not on PATH)")
}

func fetchTo(url, dest string, log func(string)) error {
	if log != nil {
		log("fetch " + url)
	}
	if strings.HasPrefix(url, "file://") {
		return copyFile(strings.TrimPrefix(url, "file://"), dest)
	}
	if !strings.HasPrefix(url, "http://") && !strings.HasPrefix(url, "https://") {
		return copyFile(url, dest)
	}
	client := &http.Client{Timeout: 5 * time.Minute}
	resp, err := client.Get(url)
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 {
		return fmt.Errorf("HTTP %s for %s", resp.Status, url)
	}
	if err := os.MkdirAll(filepath.Dir(dest), 0o755); err != nil {
		return err
	}
	f, err := os.Create(dest)
	if err != nil {
		return err
	}
	defer f.Close()
	_, err = io.Copy(f, resp.Body)
	return err
}

func copyFile(src, dest string) error {
	in, err := os.Open(src)
	if err != nil {
		return err
	}
	defer in.Close()
	if err := os.MkdirAll(filepath.Dir(dest), 0o755); err != nil {
		return err
	}
	out, err := os.Create(dest)
	if err != nil {
		return err
	}
	defer out.Close()
	_, err = io.Copy(out, in)
	return err
}

func cacheDir() string {
	base := os.Getenv("LOCALAPPDATA")
	if base == "" {
		base = os.TempDir()
	}
	dir := filepath.Join(base, "KnobHub", "cache")
	_ = os.MkdirAll(dir, 0o755)
	return dir
}

func verifiedFile(url, wantHash, name string, log func(string)) (string, error) {
	dest := filepath.Join(cacheDir(), name)
	if err := fetchTo(url, dest, log); err != nil {
		return "", err
	}
	got, err := FileSHA256(dest)
	if err != nil {
		return "", err
	}
	if !SameHash(wantHash, got) {
		return "", fmt.Errorf("%s hash mismatch\n  manifest %s\n  file     %s", name, strings.ToLower(wantHash), got)
	}
	if log != nil {
		log(name + " hash ok")
	}
	return dest, nil
}

func readRunningSeq(py, port string) (uint32, bool) {
	dir, err := os.MkdirTemp("", "knob-ota")
	if err != nil {
		return 0, false
	}
	defer os.RemoveAll(dir)
	a := filepath.Join(dir, "a.bin")
	b := filepath.Join(dir, "b.bin")
	if readFlash(py, port, otaDataAddr, 32, a) != nil {
		return 0, false
	}
	if readFlash(py, port, otaDataAddr+0x1000, 32, b) != nil {
		return 0, false
	}
	ab, _ := os.ReadFile(a)
	bb, _ := os.ReadFile(b)
	return ParseOtaSeq(ab, bb)
}

// Install writes the program without touching NVS at 0x11000.
// Bootloader and partition table are written only when the layout is older
// than the manifest requires.
func Install(port string, dev Device, man Manifest, prog Program, log func(string), progress func(int)) error {
	py, err := pythonCommand()
	if err != nil {
		return err
	}
	if prog.SHA256 == "" || prog.BinURL() == "" {
		return fmt.Errorf("%s has no bin url or sha256", prog.ID)
	}
	appURL := ResolveURL(man.base, prog.BinURL())
	appPath, err := verifiedFile(appURL, prog.SHA256, prog.ID+"-"+prog.Version+".bin", log)
	if err != nil {
		return err
	}
	var files []flashFile
	if NeedsLayout(dev, man, prog) {
		if log != nil {
			log("layout change: writing bootloader and partition table; NVS at 0x11000 is not in the write list")
		}
		if man.Bootloader.URL == "" || man.PartitionTable.URL == "" {
			return fmt.Errorf("this install needs a bootloader and partition table in the manifest")
		}
		boff := man.Bootloader.Offset
		if boff == 0 {
			boff = bootAddr
		}
		poff := man.PartitionTable.Offset
		if poff == 0 {
			poff = partAddr
		}
		bp, err := verifiedFile(ResolveURL(man.base, man.Bootloader.URL), man.Bootloader.SHA256, "bootloader.bin", log)
		if err != nil {
			return err
		}
		pp, err := verifiedFile(ResolveURL(man.base, man.PartitionTable.URL), man.PartitionTable.SHA256, "partition-table.bin", log)
		if err != nil {
			return err
		}
		files = append(files, flashFile{Offset: boff, Path: bp, Label: "bootloader"}, flashFile{Offset: poff, Path: pp, Label: "partition"})
		files = append(files, flashFile{Offset: ota0Addr, Path: appPath, Label: prog.ID})
		otaPath := filepath.Join(cacheDir(), "otadata.bin")
		if err := os.WriteFile(otaPath, OtaSelect(1), 0o644); err != nil {
			return err
		}
		files = append(files, flashFile{Offset: otaDataAddr, Path: otaPath, Label: "otadata"})
	} else {
		seq, ok := readRunningSeq(py, port)
		next := uint32(1)
		if ok && seq > 0 && seq < 1000000 {
			next = seq + 1
		}
		off := AppOffset(next)
		if log != nil {
			log(fmt.Sprintf("app-only update to 0x%x (otadata seq %d). NVS is not written.", off, next))
		}
		files = append(files, flashFile{Offset: off, Path: appPath, Label: prog.ID})
		otaPath := filepath.Join(cacheDir(), "otadata.bin")
		if err := os.WriteFile(otaPath, OtaSelect(next), 0o644); err != nil {
			return err
		}
		files = append(files, flashFile{Offset: otaDataAddr, Path: otaPath, Label: "otadata"})
	}
	if progress != nil {
		progress(15)
	}
	err = writeFlash(py, port, files, log, func(pct int) {
		if progress != nil {
			progress(15 + pct*80/100)
		}
	})
	if err != nil {
		return err
	}
	if progress != nil {
		progress(100)
	}
	if log != nil {
		log("flash finished, board reset")
	}
	return nil
}

func RestoreFactory(port, image string, log func(string), progress func(int)) error {
	py, err := pythonCommand()
	if err != nil {
		return err
	}
	if log != nil {
		log("factory image at 0x0. If the file covers 0x11000, saved Wi-Fi is erased.")
	}
	err = writeFlash(py, port, []flashFile{{Offset: 0, Path: image, Label: "factory"}}, log, func(pct int) {
		if progress != nil {
			progress(pct)
		}
	})
	return err
}
