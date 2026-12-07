package main

import (
	"encoding/binary"
	"hash/crc32"
	"testing"
)

func TestBanner(t *testing.T) {
	d, ok := ParseBanner("I (123) knob: KNOBAPP id=desk_radar ver=1.3.0 layout=1 slot=ota_0\n")
	if !ok || d.ID != "desk_radar" || d.Version != "1.3.0" || d.Layout != 1 || d.Slot != "ota_0" {
		t.Fatalf("%+v %v", d, ok)
	}
}

func TestVersion(t *testing.T) {
	if CompareVersion("1.3.0", "1.2.0") <= 0 {
		t.Fatal("newer")
	}
	if CompareVersion("1.3.0", "1.3.0") != 0 {
		t.Fatal("equal")
	}
	if CompareVersion("1.3.0", "1.10.0") >= 0 {
		t.Fatal("1.10 is newer")
	}
}

func TestOtaCRC(t *testing.T) {
	img := OtaSelect(1)
	seq := binary.LittleEndian.Uint32(img[0:4])
	if seq != 1 {
		t.Fatal(seq)
	}
	got, ok := ParseOtaSeq(img[:32], nil)
	if !ok || got != 1 {
		t.Fatalf("parse %d %v", got, ok)
	}
	sum := crc32.Update(0xFFFFFFFF, crc32.IEEETable, img[0:4])
	crc := binary.LittleEndian.Uint32(img[28:32])
	if sum != crc {
		t.Fatalf("crc %08x %08x", sum, crc)
	}
	if AppOffset(1) != ota0Addr || AppOffset(2) != ota1Addr {
		t.Fatal("offset")
	}
}

func TestLayout(t *testing.T) {
	man := Manifest{LayoutVersion: 1}
	prog := Program{MinBootloader: 1, MinPartition: 1}
	if !NeedsLayout(Device{}, man, prog) {
		t.Fatal("unknown device needs the layout")
	}
	if NeedsLayout(Device{Seen: true, Layout: 1}, man, prog) {
		t.Fatal("current layout")
	}
	if ProgramStatus(Device{Seen: true, ID: "desk_radar", Version: "1.2.0"}, Program{ID: "desk_radar", Version: "1.3.0"}) != "update available" {
		t.Fatal("status")
	}
}

func TestResolve(t *testing.T) {
	base := "https://github.com/kylekanderka/knob-hub/releases/latest/download/manifest.json"
	if got := ResolveURL(base, "desk_radar.bin"); got != "https://github.com/kylekanderka/knob-hub/releases/latest/download/desk_radar.bin" {
		t.Fatal(got)
	}
	abs := "https://github.com/kylekanderka/knob-hub/releases/download/v1.3.0/desk_radar.bin"
	if ResolveURL(base, abs) != abs {
		t.Fatal("abs")
	}
}
