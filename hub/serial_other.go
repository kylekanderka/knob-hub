//go:build !windows

package main

func listPorts() []string { return nil }

func preferredPort(ports []string) string { return "" }

func identifyPort(port string) (Device, string, error) {
	return Device{}, "", errString("serial identify is implemented in the Windows hub")
}
