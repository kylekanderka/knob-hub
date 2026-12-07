package main

import (
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"hash/crc32"
	"os"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"
)

const (
	otaDataAddr = 0x18000
	ota0Addr    = 0x20000
	ota1Addr    = 0x620000
	bootAddr    = 0x2000
	partAddr    = 0x10000
	nvsAddr     = 0x11000
)

type imageRef struct {
	Version int    `json:"version"`
	URL     string `json:"url"`
	SHA256  string `json:"sha256"`
	Offset  uint32 `json:"offset"`
}

type Program struct {
	ID            string `json:"id"`
	Name          string `json:"name"`
	Description   string `json:"description"`
	Version       string `json:"version"`
	AppBinURL     string `json:"app_bin_url"`
	URL           string `json:"url"`
	SHA256        string `json:"sha256"`
	Offset        uint32 `json:"offset"`
	MinBootloader int    `json:"min_bootloader"`
	MinPartition  int    `json:"min_partition"`
}

func (p Program) BinURL() string {
	if p.AppBinURL != "" {
		return p.AppBinURL
	}
	return p.URL
}

type Manifest struct {
	LayoutVersion  int      `json:"layout_version"`
	Bootloader     imageRef `json:"bootloader"`
	PartitionTable imageRef `json:"partition_table"`
	Programs       []Program `json:"programs"`
	base           string
}

type Device struct {
	ID      string
	Version string
	Layout  int
	Slot    string
	Seq     uint32
	HasSeq  bool
	Seen    bool
}

type flashFile struct {
	Offset uint32
	Path   string
	Label  string
}

var bannerRE = regexp.MustCompile(`KNOBAPP id=(\S+) ver=(\S+) layout=(\d+)(?: slot=(\S+))?`)

func ParseBanner(text string) (Device, bool) {
	m := bannerRE.FindStringSubmatch(text)
	if m == nil {
		return Device{}, false
	}
	layout, _ := strconv.Atoi(m[3])
	return Device{ID: m[1], Version: m[2], Layout: layout, Slot: m[4], Seen: true}, true
}

func CompareVersion(a, b string) int {
	ap := splitVer(a)
	bp := splitVer(b)
	for i := 0; i < 3; i++ {
		if ap[i] != bp[i] {
			return ap[i] - bp[i]
		}
	}
	return 0
}

func splitVer(s string) [3]int {
	var out [3]int
	parts := strings.Split(s, ".")
	for i := 0; i < len(parts) && i < 3; i++ {
		n, _ := strconv.Atoi(strings.TrimSpace(parts[i]))
		out[i] = n
	}
	return out
}

func LoadManifest(data []byte) (Manifest, error) {
	var m Manifest
	if err := json.Unmarshal(data, &m); err != nil {
		return m, err
	}
	if len(m.Programs) == 0 {
		return m, fmt.Errorf("manifest has no programs")
	}
	return m, nil
}

func ResolveURL(base, ref string) string {
	ref = strings.TrimSpace(ref)
	if ref == "" {
		return ""
	}
	if strings.HasPrefix(ref, "https://") || strings.HasPrefix(ref, "http://") {
		return ref
	}
	if strings.HasPrefix(base, "https://") || strings.HasPrefix(base, "http://") {
		i := strings.LastIndex(base, "/")
		if i < 0 {
			return ref
		}
		return base[:i+1] + ref
	}
	if base == "" {
		return ref
	}
	return filepath.Join(base, filepath.FromSlash(ref))
}

func FileSHA256(p string) (string, error) {
	b, err := os.ReadFile(p)
	if err != nil {
		return "", err
	}
	sum := sha256.Sum256(b)
	return hex.EncodeToString(sum[:]), nil
}

func SameHash(want, got string) bool {
	want = strings.ToLower(strings.TrimSpace(want))
	got = strings.ToLower(strings.TrimSpace(got))
	return want != "" && want == got
}

// OtaSelect builds an otadata image that boots ota_seq.
// seq 1 selects ota_0, seq 2 selects ota_1, and so on.
// The state is UNDEFINED so a PC-verified image is not waiting on rollback.
func OtaSelect(seq uint32) []byte {
	buf := make([]byte, 0x2000)
	for i := range buf {
		buf[i] = 0xFF
	}
	entry := make([]byte, 32)
	for i := range entry {
		entry[i] = 0xFF
	}
	binary.LittleEndian.PutUint32(entry[0:4], seq)
	for i := 4; i < 24; i++ {
		entry[i] = 0
	}
	binary.LittleEndian.PutUint32(entry[24:28], 0xFFFFFFFF)
	sum := crc32.Update(0xFFFFFFFF, crc32.IEEETable, entry[0:4])
	binary.LittleEndian.PutUint32(entry[28:32], sum)
	copy(buf[0:], entry)
	copy(buf[0x1000:], entry)
	return buf
}

func ParseOtaSeq(a, b []byte) (uint32, bool) {
	best := uint32(0)
	ok := false
	for _, raw := range [][]byte{a, b} {
		if len(raw) < 32 {
			continue
		}
		seq := binary.LittleEndian.Uint32(raw[0:4])
		state := binary.LittleEndian.Uint32(raw[24:28])
		crc := binary.LittleEndian.Uint32(raw[28:32])
		sum := crc32.Update(0xFFFFFFFF, crc32.IEEETable, raw[0:4])
		if seq == 0xFFFFFFFF || crc != sum {
			continue
		}
		if state == 3 || state == 4 { // INVALID, ABORTED
			continue
		}
		if !ok || seq > best {
			best = seq
			ok = true
		}
	}
	return best, ok
}

func AppOffset(seq uint32) uint32 {
	if seq == 0 || (seq-1)%2 == 0 {
		return ota0Addr
	}
	return ota1Addr
}

func NeedsLayout(dev Device, man Manifest, prog Program) bool {
	if !dev.Seen || dev.Layout <= 0 {
		return true
	}
	if dev.Layout < man.LayoutVersion || dev.Layout < prog.MinPartition || dev.Layout < prog.MinBootloader {
		return true
	}
	return false
}

func ProgramStatus(dev Device, prog Program) string {
	if !dev.Seen || dev.ID == "" {
		return "not identified"
	}
	if dev.ID != prog.ID {
		return "other program installed"
	}
	switch cmp := CompareVersion(dev.Version, prog.Version); {
	case cmp < 0:
		return "update available"
	case cmp > 0:
		return "newer than manifest"
	default:
		return "installed"
	}
}
