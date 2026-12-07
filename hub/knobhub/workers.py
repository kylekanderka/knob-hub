"""Serial, network, and esptool work. None of this may run on the UI thread."""

from __future__ import annotations

import json
import os
import subprocess
import sys
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path

import serial
from serial.tools import list_ports

from knobhub.logging_setup import logger
from knobhub.logic import (
    BOOT_ADDR,
    NVS_ADDR,
    OTA_DATA_ADDR,
    PART_ADDR,
    Device,
    FlashFile,
    Manifest,
    Program,
    app_offset,
    file_sha256,
    load_manifest,
    needs_layout,
    ota_select,
    parse_banner,
    parse_ota_seq,
    resolve_url,
    same_hash,
)

log = logger()


class HubError(Exception):
    """A problem we can explain in one sentence."""


def list_serial_ports(cancel: threading.Event | None = None) -> list[tuple[str, str, bool]]:
    """Return (device, label, preferred). Does not open the ports."""
    if cancel and cancel.is_set():
        return []
    log.info("scanning serial ports")
    found = []
    for port in list_ports.comports():
        if cancel and cancel.is_set():
            break
        preferred = (port.vid == 0x1A86 and port.pid == 0x55D3) or "CH343" in (port.description or "").upper()
        label = port.device
        if port.description:
            label = f"{port.device}  {port.description}"
        found.append((port.device, label, preferred))
        log.info("port %s vid=%s pid=%s %s", port.device, port.vid, port.pid, port.description)
    found.sort(key=lambda item: (not item[2], item[0]))
    if not found:
        log.info("no serial ports")
    return found


def _open_port(port: str, cancel: threading.Event) -> serial.Serial:
    box: dict = {}

    def opener():
        try:
            handle = serial.Serial()
            handle.port = port
            handle.baudrate = 115200
            handle.timeout = 0.2
            handle.write_timeout = 3
            handle.open()
            box["ser"] = handle
        except Exception as exc:  # noqa: BLE001 - shown to the owner
            box["err"] = exc

    thread = threading.Thread(target=opener, name="knobhub-open", daemon=True)
    thread.start()
    thread.join(3.0)
    if thread.is_alive():
        log.error("serial open timed out after 3s: %s", port)
        raise HubError(f"Couldn't open {port} within 3 seconds. Unplug the board, plug it back in, and press Retry.")
    if "err" in box:
        exc = box["err"]
        text = str(exc).lower()
        log.error("serial open failed: %s", exc)
        if "permission" in text or "access is denied" in text or "busy" in text:
            raise HubError(f"{port} is busy. Close any other serial program and press Retry.") from exc
        if "filenotfound" in text or "cannot find" in text or "no such file" in text:
            raise HubError(f"{port} is not there anymore. Press Retry after the board is plugged in.") from exc
        raise HubError(f"Couldn't open {port}. {exc}") from exc
    if cancel.is_set():
        box["ser"].close()
        raise HubError("Cancelled.")
    return box["ser"]


def _collect(handle: serial.Serial, seconds: float, cancel: threading.Event, send_query: bool) -> str:
    if send_query:
        handle.write(b"KNOBAPP?\r\n")
        handle.flush()
        log.info("sent KNOBAPP?")
    end = time.monotonic() + seconds
    chunks = []
    while time.monotonic() < end:
        if cancel.is_set():
            raise HubError("Cancelled.")
        data = handle.read(512)
        if data:
            chunks.append(data.decode("utf-8", errors="replace"))
            if parse_banner("".join(chunks)):
                break
    return "".join(chunks)


def read_banner(port: str, cancel: threading.Event | None = None) -> Device:
    cancel = cancel or threading.Event()
    log.info("identify %s", port)
    handle = _open_port(port, cancel)
    try:
        text = _collect(handle, 3.0, cancel, send_query=True)
        device = parse_banner(text)
        if device:
            log.info("banner %s %s layout %s slot %s", device.id, device.version, device.layout, device.slot)
            return device
        log.info("no banner in 3s, pulsing RTS to reset the board")
        try:
            handle.dtr = False
            handle.rts = True
            time.sleep(0.12)
            handle.rts = False
        except Exception as exc:  # noqa: BLE001
            log.warning("RTS reset failed: %s", exc)
        text += _collect(handle, 3.0, cancel, send_query=True)
        device = parse_banner(text)
        if not device:
            log.error("banner missing after reset. tail=%r", text[-300:])
            raise HubError(
                "The board did not answer with a KNOBAPP line. "
                "If a serial monitor is open, close it and press Retry."
            )
        log.info("banner after reset %s %s", device.id, device.version)
        return device
    finally:
        try:
            handle.close()
        except Exception:
            log.exception("closing serial")


def fetch_manifest(url: str, timeout: float = 10.0) -> tuple[Manifest, str]:
    log.info("manifest fetch %s timeout %.0fs", url, timeout)
    request = urllib.request.Request(url, headers={"User-Agent": "KnobHub/1.1"})
    try:
        with urllib.request.urlopen(request, timeout=timeout) as response:
            payload = response.read(2_000_000)
            final = response.geturl()
    except urllib.error.URLError as exc:
        log.error("manifest network error: %s", exc)
        reason = getattr(exc, "reason", exc)
        if isinstance(reason, TimeoutError) or "timed out" in str(exc).lower():
            raise HubError("The manifest server did not answer in time. You may be offline. Press Retry, or load a local manifest.") from exc
        raise HubError("Couldn't download the manifest. You appear to be offline, or the link is wrong. Press Retry, or load a local manifest.") from exc
    except TimeoutError as exc:
        log.error("manifest timeout")
        raise HubError("The manifest server did not answer in time. You may be offline. Press Retry, or load a local manifest.") from exc
    try:
        data = json.loads(payload.decode("utf-8"))
        base = final or url
        manifest = load_manifest(data, base=base)
    except (UnicodeError, json.JSONDecodeError, ValueError) as exc:
        log.error("manifest parse: %s", exc)
        raise HubError(f"The manifest is not valid JSON. {exc}") from exc
    log.info("manifest ok programs=%d layout=%s", len(manifest.programs), manifest.layout_version)
    return manifest, base


def _cache_dir() -> Path:
    base = os.environ.get("LOCALAPPDATA") or str(Path.home() / ".local" / "share")
    path = Path(base) / "KnobHub" / "cache"
    path.mkdir(parents=True, exist_ok=True)
    return path


def _download(url: str, dest: Path, timeout: float, cancel: threading.Event) -> None:
    if cancel.is_set():
        raise HubError("Cancelled.")
    log.info("download %s", url)
    if url.startswith("http://") or url.startswith("https://"):
        request = urllib.request.Request(url, headers={"User-Agent": "KnobHub/1.1"})
        try:
            with urllib.request.urlopen(request, timeout=timeout) as response, dest.open("wb") as handle:
                while True:
                    if cancel.is_set():
                        raise HubError("Cancelled.")
                    chunk = response.read(64 * 1024)
                    if not chunk:
                        break
                    handle.write(chunk)
        except HubError:
            raise
        except Exception as exc:  # noqa: BLE001
            log.error("download failed: %s", exc)
            raise HubError(f"Download failed. {exc}") from exc
        return
    source = Path(url)
    if not source.is_file():
        raise HubError(f"Missing file {url}")
    dest.write_bytes(source.read_bytes())


def _verified(url: str, digest: str, name: str, cancel: threading.Event) -> Path:
    dest = _cache_dir() / name
    _download(url, dest, 60, cancel)
    got = file_sha256(str(dest))
    if not same_hash(digest, got):
        log.error("hash mismatch %s want %s got %s", name, digest, got)
        raise HubError(f"{name} does not match the manifest hash. Nothing was flashed.")
    log.info("hash ok %s", name)
    return dest


def _esptool_cmd(args: list[str]) -> list[str]:
    if getattr(sys, "frozen", False):
        return [sys.executable, "--esptool", *args]
    return [sys.executable, "-m", "esptool", *args]


def _run_esptool(args: list[str], cancel: threading.Event, on_line, on_progress) -> None:
    cmd = _esptool_cmd(args)
    log.info("esptool %s", " ".join(args[:8]))
    proc = subprocess.Popen(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        bufsize=1,
    )
    try:
        assert proc.stdout is not None
        while True:
            if cancel.is_set():
                proc.terminate()
                try:
                    proc.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    proc.kill()
                raise HubError("Flash cancelled. The board was reset by esptool; press Identify.")
            line = proc.stdout.readline()
            if line:
                text = line.rstrip()
                log.info("esptool %s", text)
                if on_line:
                    on_line(text)
                if on_progress and "%" in text:
                    for token in text.replace("(", " ").replace(")", " ").split():
                        if token.endswith("%") and token[:-1].isdigit():
                            on_progress(int(token[:-1]))
                continue
            if proc.poll() is not None:
                break
            time.sleep(0.05)
        code = proc.wait(timeout=5)
    finally:
        if proc.poll() is None:
            proc.kill()
    if code != 0:
        raise HubError(f"esptool stopped with code {code}. The port may be busy. Press Retry.")


def _read_seq(port: str, cancel: threading.Event) -> tuple[int, bool]:
    folder = _cache_dir() / "otaread"
    folder.mkdir(parents=True, exist_ok=True)
    first = folder / "a.bin"
    second = folder / "b.bin"
    common = ["--chip", "esp32p4", "--port", port, "--baud", "115200", "--before", "default-reset", "--after", "no-reset", "read-flash"]
    _run_esptool([*common, hex(OTA_DATA_ADDR), "32", str(first)], cancel, None, None)
    _run_esptool([*common, hex(OTA_DATA_ADDR + 0x1000), "32", str(second)], cancel, None, None)
    return parse_ota_seq(first.read_bytes(), second.read_bytes())


def install_program(port: str, device: Device, manifest: Manifest, program: Program, cancel: threading.Event, on_line, on_progress) -> None:
    if not port:
        raise HubError("Choose the CH343 COM port first.")
    if not program.sha256 or not program.bin_url():
        raise HubError(f"{program.name} has no firmware file in the manifest.")
    app_url = resolve_url(manifest.base, program.bin_url())
    app_path = _verified(app_url, program.sha256, f"{program.id}-{program.version}.bin", cancel)
    files: list[FlashFile] = []
    if needs_layout(device, manifest, program):
        log.info("layout flash; NVS at 0x%x is not in the write list", NVS_ADDR)
        if not manifest.bootloader.url or not manifest.partition_table.url:
            raise HubError("This board needs a bootloader and partition table, and the manifest does not include them.")
        boot = _verified(resolve_url(manifest.base, manifest.bootloader.url), manifest.bootloader.sha256, "bootloader.bin", cancel)
        part = _verified(resolve_url(manifest.base, manifest.partition_table.url), manifest.partition_table.sha256, "partition-table.bin", cancel)
        files.append(FlashFile(manifest.bootloader.offset or BOOT_ADDR, str(boot), "bootloader"))
        files.append(FlashFile(manifest.partition_table.offset or PART_ADDR, str(part), "partition"))
        files.append(FlashFile(0x20000, str(app_path), program.id))
        ota = _cache_dir() / "otadata.bin"
        ota.write_bytes(ota_select(1))
        files.append(FlashFile(OTA_DATA_ADDR, str(ota), "otadata"))
    else:
        seq, ok = _read_seq(port, cancel)
        nxt = seq + 1 if ok and 0 < seq < 1_000_000 else 1
        offset = app_offset(nxt)
        log.info("app-only write at 0x%x seq %s; NVS not written", offset, nxt)
        files.append(FlashFile(offset, str(app_path), program.id))
        ota = _cache_dir() / "otadata.bin"
        ota.write_bytes(ota_select(nxt))
        files.append(FlashFile(OTA_DATA_ADDR, str(ota), "otadata"))
    if on_progress:
        on_progress(10)
    args = [
        "--chip", "esp32p4",
        "--port", port,
        "--baud", "921600",
        "--before", "default-reset",
        "--after", "hard-reset",
        "write-flash",
        "--flash-mode", "dio",
        "--flash-freq", "80m",
        "--flash-size", "32MB",
    ]
    for item in files:
        args.extend([hex(item.offset), item.path])
    _run_esptool(args, cancel, on_line, on_progress)
    log.info("flash finished")


def restore_factory(port: str, image: str, cancel: threading.Event, on_line, on_progress) -> None:
    log.info("factory image %s at 0x0 (may erase NVS)", image)
    _run_esptool(
        [
            "--chip", "esp32p4",
            "--port", port,
            "--baud", "921600",
            "--before", "default-reset",
            "--after", "hard-reset",
            "write-flash",
            "--flash-mode", "dio",
            "--flash-freq", "80m",
            "--flash-size", "32MB",
            "0x0",
            image,
        ],
        cancel,
        on_line,
        on_progress,
    )
