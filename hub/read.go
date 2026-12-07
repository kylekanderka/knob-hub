package main

import "os"

func syscallRead(path string) ([]byte, error) {
	return os.ReadFile(path)
}
