//go:build !windows

package main

import "fmt"

func main() {
	fmt.Println("Knob Hub is a Windows program. Build it with: GOOS=windows GOARCH=amd64 go build -tags bundle -o KnobHub.exe")
}
