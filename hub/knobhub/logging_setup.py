"""Rotating log, crash hooks, and a watchdog for a stuck UI thread."""

from __future__ import annotations

import faulthandler
import logging
import os
import sys
import threading
import traceback
from logging.handlers import RotatingFileHandler
from pathlib import Path

LOG_NAME = "knobhub"
_HOOKS = False
_WATCHDOG = False
_LOG_FILE: Path | None = None


def log_dir() -> Path:
    base = os.environ.get("LOCALAPPDATA")
    if not base:
        base = str(Path.home() / ".local" / "share")
    path = Path(base) / "KnobHub" / "logs"
    path.mkdir(parents=True, exist_ok=True)
    return path


def log_path() -> Path:
    return log_dir() / "knobhub.log"


def setup_logging() -> Path:
    global _LOG_FILE
    path = log_path()
    logger = logging.getLogger(LOG_NAME)
    logger.setLevel(logging.INFO)
    logger.handlers.clear()
    handler = RotatingFileHandler(path, maxBytes=512_000, backupCount=3, encoding="utf-8")
    handler.setFormatter(logging.Formatter("%(asctime)s %(levelname)s %(message)s"))
    logger.addHandler(handler)
    stream = logging.StreamHandler()
    stream.setFormatter(logging.Formatter("%(asctime)s %(levelname)s %(message)s"))
    logger.addHandler(stream)
    _LOG_FILE = path
    logger.info("Knob Hub 1.1 log %s", path)
    return path


def logger() -> logging.Logger:
    return logging.getLogger(LOG_NAME)


def install_hooks(show_error) -> None:
    """show_error(text) must be safe to call from any thread (it should marshal to the UI)."""
    global _HOOKS
    if _HOOKS:
        return
    _HOOKS = True
    log = logger()
    if _LOG_FILE is not None:
        try:
            handle = open(_LOG_FILE, "a", encoding="utf-8")
            faulthandler.enable(handle, all_threads=True)
        except OSError as exc:
            log.warning("faulthandler not attached: %s", exc)

    def format_exc(typ, value, tb) -> str:
        return "".join(traceback.format_exception(typ, value, tb))

    def hook(typ, value, tb):
        text = format_exc(typ, value, tb)
        log.error("unhandled on main thread\n%s", text)
        try:
            show_error(text)
        except Exception:
            log.exception("error dialog failed")

    def thread_hook(args):
        text = format_exc(args.exc_type, args.exc_value, args.exc_traceback)
        log.error("unhandled on worker %s\n%s", getattr(args.thread, "name", "?"), text)
        try:
            show_error(text)
        except Exception:
            log.exception("error dialog failed")

    sys.excepthook = hook
    threading.excepthook = thread_hook


def start_watchdog(beat, dump_after: float = 5.0) -> None:
    """beat() returns the monotonic time of the last UI heartbeat."""
    global _WATCHDOG
    if _WATCHDOG:
        return
    _WATCHDOG = True

    def loop():
        import time

        log = logger()
        while True:
            time.sleep(1.0)
            try:
                last = beat()
            except Exception:
                log.exception("watchdog beat failed")
                continue
            stalled = time.monotonic() - last
            if stalled > dump_after:
                log.error("UI unresponsive for %.1fs; dumping every thread", stalled)
                if _LOG_FILE is not None:
                    try:
                        with open(_LOG_FILE, "a", encoding="utf-8") as handle:
                            handle.write(f"\n--- watchdog stack dump after {stalled:.1f}s ---\n")
                            faulthandler.dump_traceback(handle, all_threads=True)
                            handle.write("--- end watchdog stack dump ---\n")
                    except OSError:
                        log.exception("could not write the stack dump")
                time.sleep(30)

    threading.Thread(target=loop, name="knobhub-watchdog", daemon=True).start()
