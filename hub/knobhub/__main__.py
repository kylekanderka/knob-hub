"""Knob Hub 1.1 entry point. The window is shown before any serial or network call."""

from __future__ import annotations

import os
import sys

os.environ.setdefault("QT_ENABLE_HIGHDPI_SCALING", "1")
os.environ.setdefault("QT_SCALE_FACTOR_ROUNDING_POLICY", "PassThrough")


def _esptool_child() -> int:
    import esptool

    try:
        esptool.main(sys.argv[2:])
    except SystemExit as exc:
        code = exc.code
        if code is None or code == 0:
            return 0
        return code if isinstance(code, int) else 1
    return 0


def main() -> int:
    if len(sys.argv) > 1 and sys.argv[1] == "--esptool":
        return _esptool_child()

    from PySide6.QtCore import QObject, Qt, Signal
    from PySide6.QtWidgets import QApplication

    from knobhub import __version__
    from knobhub.logging_setup import install_hooks, logger, setup_logging, start_watchdog
    from knobhub.window import ErrorDialog, MainWindow, app_icon

    setup_logging()
    log = logger()
    log.info("starting Knob Hub %s", __version__)

    app = QApplication(sys.argv)
    app.setApplicationName("Knob Hub")
    app.setApplicationVersion(__version__)
    app.setWindowIcon(app_icon())
    app.setHighDpiScaleFactorRoundingPolicy(Qt.HighDpiScaleFactorRoundingPolicy.PassThrough)

    window = MainWindow(autostart=True)
    window.show()

    class Bridge(QObject):
        error = Signal(str)

    bridge = Bridge()
    bridge.error.connect(lambda text: ErrorDialog(text, window).exec())

    def show_error(text: str) -> None:
        bridge.error.emit(text)

    install_hooks(show_error)
    start_watchdog(lambda: window.beat)
    log.info("window shown")
    return app.exec()


if __name__ == "__main__":
    raise SystemExit(main())
