package main

type errString string

func (e errString) Error() string { return string(e) }

var errNoBundle = errString("no embedded esptool in this build")
