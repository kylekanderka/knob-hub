"""Manifest, version, and otadata helpers. No UI and no serial port."""

from __future__ import annotations

import hashlib
import re
import struct
import zlib
from dataclasses import dataclass, field

OTA_DATA_ADDR = 0x18000
OTA0_ADDR = 0x20000
OTA1_ADDR = 0x620000
BOOT_ADDR = 0x2000
PART_ADDR = 0x10000
NVS_ADDR = 0x11000

BANNER_RE = re.compile(r"KNOBAPP id=(\S+) ver=(\S+) layout=(\d+)(?: slot=(\S+))?")

DEFAULT_MANIFEST = "https://github.com/kylekanderka/knob-hub/releases/latest/download/manifest.json"


@dataclass
class ImageRef:
    version: int = 0
    url: str = ""
    sha256: str = ""
    offset: int = 0


@dataclass
class Program:
    id: str
    name: str
    description: str
    version: str
    app_bin_url: str
    sha256: str
    offset: int = 0
    min_bootloader: int = 0
    min_partition: int = 0

    def bin_url(self) -> str:
        return self.app_bin_url


@dataclass
class Manifest:
    layout_version: int
    bootloader: ImageRef
    partition_table: ImageRef
    programs: list[Program]
    base: str = ""


@dataclass
class Device:
    id: str = ""
    version: str = ""
    layout: int = 0
    slot: str = ""
    seq: int = 0
    has_seq: bool = False
    seen: bool = False


@dataclass
class FlashFile:
    offset: int
    path: str
    label: str = ""


def parse_banner(text: str) -> Device | None:
    match = BANNER_RE.search(text or "")
    if not match:
        return None
    return Device(
        id=match.group(1),
        version=match.group(2),
        layout=int(match.group(3)),
        slot=match.group(4) or "",
        seen=True,
    )


def compare_version(left: str, right: str) -> int:
    a, b = _parts(left), _parts(right)
    if a > b:
        return 1
    if a < b:
        return -1
    return 0


def _parts(text: str) -> tuple[int, int, int]:
    nums = []
    for piece in (text or "").split(".")[:3]:
        digits = ""
        for ch in piece.strip():
            if ch.isdigit():
                digits += ch
            else:
                break
        nums.append(int(digits) if digits else 0)
    while len(nums) < 3:
        nums.append(0)
    return nums[0], nums[1], nums[2]


def load_manifest(data: dict, base: str = "") -> Manifest:
    programs = []
    for raw in data.get("programs") or []:
        url = raw.get("app_bin_url") or raw.get("url") or ""
        programs.append(
            Program(
                id=str(raw.get("id") or ""),
                name=str(raw.get("name") or raw.get("id") or "Program"),
                description=str(raw.get("description") or ""),
                version=str(raw.get("version") or ""),
                app_bin_url=str(url),
                sha256=str(raw.get("sha256") or ""),
                offset=int(raw.get("offset") or 0),
                min_bootloader=int(raw.get("min_bootloader") or 0),
                min_partition=int(raw.get("min_partition") or 0),
            )
        )
    if not programs:
        raise ValueError("This manifest has no programs.")

    def image(key: str) -> ImageRef:
        raw = data.get(key) or {}
        return ImageRef(
            version=int(raw.get("version") or 0),
            url=str(raw.get("url") or ""),
            sha256=str(raw.get("sha256") or ""),
            offset=int(raw.get("offset") or 0),
        )

    return Manifest(
        layout_version=int(data.get("layout_version") or 0),
        bootloader=image("bootloader"),
        partition_table=image("partition_table"),
        programs=programs,
        base=base,
    )


def resolve_url(base: str, ref: str) -> str:
    ref = (ref or "").strip()
    if not ref:
        return ""
    if ref.startswith("https://") or ref.startswith("http://"):
        return ref
    if base.startswith("https://") or base.startswith("http://"):
        slash = base.rfind("/")
        if slash < 0:
            return ref
        return base[: slash + 1] + ref
    if not base:
        return ref
    from pathlib import Path

    return str(Path(base) / ref)


def file_sha256(path: str) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def same_hash(want: str, got: str) -> bool:
    want = (want or "").strip().lower()
    got = (got or "").strip().lower()
    return bool(want) and want == got


def ota_select(seq: int) -> bytes:
    """otadata image. seq 1 boots ota_0, seq 2 boots ota_1."""
    blob = bytearray(b"\xff" * 0x2000)
    entry = bytearray(b"\xff" * 32)
    struct.pack_into("<I", entry, 0, seq)
    for index in range(4, 24):
        entry[index] = 0
    struct.pack_into("<I", entry, 24, 0xFFFFFFFF)
    crc = zlib.crc32(entry[:4], 0xFFFFFFFF) & 0xFFFFFFFF
    struct.pack_into("<I", entry, 28, crc)
    blob[:32] = entry
    blob[0x1000 : 0x1000 + 32] = entry
    return bytes(blob)


def parse_ota_seq(first: bytes, second: bytes | None = None) -> tuple[int, bool]:
    best = 0
    found = False
    for raw in (first, second or b""):
        if len(raw) < 32:
            continue
        seq, state, crc = struct.unpack_from("<I", raw, 0)[0], struct.unpack_from("<I", raw, 24)[0], struct.unpack_from("<I", raw, 28)[0]
        expect = zlib.crc32(raw[:4], 0xFFFFFFFF) & 0xFFFFFFFF
        if seq == 0xFFFFFFFF or crc != expect or state in (3, 4):
            continue
        if not found or seq > best:
            best = seq
            found = True
    return best, found


def app_offset(seq: int) -> int:
    if seq == 0 or (seq - 1) % 2 == 0:
        return OTA0_ADDR
    return OTA1_ADDR


def needs_layout(device: Device, manifest: Manifest, program: Program) -> bool:
    if not device.seen or device.layout <= 0:
        return True
    if device.layout < manifest.layout_version or device.layout < program.min_partition or device.layout < program.min_bootloader:
        return True
    return False


def program_status(device: Device, program: Program) -> str:
    if not device.seen or not device.id:
        return "not identified"
    if device.id != program.id:
        return "other program"
    cmp = compare_version(device.version, program.version)
    if cmp < 0:
        return "update available"
    if cmp > 0:
        return "newer on device"
    return "installed"


def action_label(device: Device, program: Program) -> str:
    status = program_status(device, program)
    if status == "update available":
        return "Update"
    if status == "installed":
        return "Reinstall"
    return "Install"
