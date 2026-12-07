package main

import "os/exec"

func look(name string) (string, error) {
	return exec.LookPath(name)
}
