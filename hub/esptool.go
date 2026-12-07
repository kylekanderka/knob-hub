package main

import (
	"bufio"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"
)

var pctRE = regexp.MustCompile(`\((\d+)\s*%\)`)

func runEsptool(py string, args []string, log func(string), progress func(int)) error {
	cmdArgs := append([]string{"-m", "esptool"}, args...)
	cmd := exec.Command(py, cmdArgs...)
	cmd.Env = append(os.Environ(), "PYTHONUNBUFFERED=1", "PYTHONIOENCODING=utf-8")
	if dir := filepath.Dir(py); dir != "" && dir != "." {
		cmd.Dir = dir
	}
	stdout, err := cmd.StdoutPipe()
	if err != nil {
		return err
	}
	stderr, err := cmd.StderrPipe()
	if err != nil {
		return err
	}
	if err := cmd.Start(); err != nil {
		return err
	}
	done := make(chan struct{})
	scan := func(r io.Reader) {
		sc := bufio.NewScanner(r)
		sc.Buffer(make([]byte, 0, 64*1024), 1024*1024)
		for sc.Scan() {
			line := sc.Text()
			if log != nil && strings.TrimSpace(line) != "" {
				log(line)
			}
			if progress != nil {
				if m := pctRE.FindStringSubmatch(line); m != nil {
					n, _ := strconv.Atoi(m[1])
					progress(n)
				}
			}
		}
	}
	go func() { scan(stdout); done <- struct{}{} }()
	go func() { scan(stderr); done <- struct{}{} }()
	<-done
	<-done
	err = cmd.Wait()
	if err != nil {
		return fmt.Errorf("esptool: %w", err)
	}
	return nil
}

func readFlash(py, port string, addr, size uint32, dest string) error {
	return runEsptool(py, []string{
		"--chip", "esp32p4",
		"--port", port,
		"--baud", "115200",
		"--before", "default-reset",
		"--after", "no-reset",
		"read-flash",
		fmt.Sprintf("0x%x", addr),
		fmt.Sprintf("0x%x", size),
		dest,
	}, nil, nil)
}

func writeFlash(py, port string, files []flashFile, log func(string), progress func(int)) error {
	args := []string{
		"--chip", "esp32p4",
		"--port", port,
		"--baud", "921600",
		"--before", "default-reset",
		"--after", "hard-reset",
		"write-flash",
		"--flash-mode", "dio",
		"--flash-freq", "80m",
		"--flash-size", "32MB",
	}
	for _, f := range files {
		args = append(args, fmt.Sprintf("0x%x", f.Offset), f.Path)
	}
	return runEsptool(py, args, log, progress)
}
