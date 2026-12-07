//go:build !bundle

package main

func bundledPython() (string, error) {
	return "", errNoBundle
}
