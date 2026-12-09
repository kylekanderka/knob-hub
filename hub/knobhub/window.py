"""Dark, high-DPI window. Widgets only; serial and network stay in workers."""

from __future__ import annotations

import sys
import threading
import time
from pathlib import Path

from PySide6.QtCore import Qt, QThread, QTimer, Signal
from PySide6.QtGui import QColor, QFont, QIcon, QPainter, QPixmap
from PySide6.QtWidgets import (
    QApplication,
    QComboBox,
    QDialog,
    QFrame,
    QHBoxLayout,
    QLabel,
    QMainWindow,
    QMessageBox,
    QPlainTextEdit,
    QFileDialog,
    QProgressBar,
    QPushButton,
    QScrollArea,
    QSizePolicy,
    QTextEdit,
    QVBoxLayout,
    QWidget,
)

from knobhub import __version__
from knobhub.logging_setup import log_dir, logger
from knobhub.logic import DEFAULT_MANIFEST, Device, Manifest, Program, action_label, program_status
from knobhub.workers import HubError, fetch_manifest, install_program, list_serial_ports, read_banner, restore_factory

log = logger()

DARK = """
* { font-family: "Segoe UI Variable", "Segoe UI", sans-serif; font-size: 14px; color: #e8eaed; }
QMainWindow, QWidget#root { background: #16181d; }
QFrame#header, QFrame#card, QFrame#drawer { background: #22262e; border-radius: 16px; }
QLabel#title { font-size: 22px; font-weight: 650; }
QLabel#muted, QLabel#desc { color: #b7bdc7; }
QLabel#badge { background: #1f6b45; color: #e7fff2; border-radius: 9px; padding: 3px 8px; }
QLabel#badgeWarn { background: #6d5316; color: #fff3d2; border-radius: 9px; padding: 3px 8px; }
QLabel#dot { min-width: 12px; max-width: 12px; min-height: 12px; max-height: 12px; border-radius: 6px; background: #8b939e; }
QPushButton { background: #2e3440; border: 0; border-radius: 10px; padding: 8px 14px; }
QPushButton:hover { background: #3a4150; }
QPushButton#primary { background: #3d8bfd; color: white; font-weight: 650; padding: 10px 18px; }
QPushButton#primary:hover { background: #5c9dff; }
QPushButton:disabled { color: #8b939e; background: #2a2e36; }
QComboBox, QPlainTextEdit { background: #1b1e25; border: 1px solid #343a46; border-radius: 10px; padding: 6px; }
QProgressBar { background: #1b1e25; border: 0; border-radius: 7px; height: 12px; text-align: center; }
QProgressBar::chunk { background: #3d8bfd; border-radius: 7px; }
QScrollArea { border: 0; background: transparent; }
"""

LIGHT = """
* { font-family: "Segoe UI Variable", "Segoe UI", sans-serif; font-size: 14px; color: #1c1f24; }
QMainWindow, QWidget#root { background: #f4f6f8; }
QFrame#header, QFrame#card, QFrame#drawer { background: white; border-radius: 16px; }
QLabel#title { font-size: 22px; font-weight: 650; }
QLabel#muted, QLabel#desc { color: #5c6570; }
QLabel#badge { background: #d9f5e6; color: #0f6b3c; border-radius: 9px; padding: 3px 8px; }
QLabel#badgeWarn { background: #fff1cc; color: #7a4e00; border-radius: 9px; padding: 3px 8px; }
QLabel#dot { min-width: 12px; max-width: 12px; min-height: 12px; max-height: 12px; border-radius: 6px; background: #8b939e; }
QPushButton { background: #e8ecf1; border: 0; border-radius: 10px; padding: 8px 14px; }
QPushButton:hover { background: #dce3ea; }
QPushButton#primary { background: #0b6bcb; color: white; font-weight: 650; padding: 10px 18px; }
QPushButton#primary:hover { background: #2b82db; }
QPushButton:disabled { color: #8b939e; background: #eef1f4; }
QComboBox, QPlainTextEdit { background: #f8fafc; border: 1px solid #d5dbe3; border-radius: 10px; padding: 6px; }
QProgressBar { background: #e6ebf1; border: 0; border-radius: 7px; height: 12px; }
QProgressBar::chunk { background: #0b6bcb; border-radius: 7px; }
QScrollArea { border: 0; background: transparent; }
"""


def app_icon() -> QIcon:
    pix = QPixmap(64, 64)
    pix.fill(Qt.GlobalColor.transparent)
    painter = QPainter(pix)
    painter.setRenderHint(QPainter.RenderHint.Antialiasing)
    painter.setPen(Qt.PenStyle.NoPen)
    painter.setBrush(QColor("#3d8bfd"))
    painter.drawEllipse(2, 2, 60, 60)
    painter.setBrush(Qt.BrushStyle.NoBrush)
    painter.setPen(QColor("white"))
    pen = painter.pen()
    pen.setWidth(3)
    painter.setPen(pen)
    painter.drawEllipse(18, 18, 28, 28)
    painter.drawLine(32, 14, 32, 32)
    painter.end()
    return QIcon(pix)


class ErrorDialog(QDialog):
    def __init__(self, details: str, parent=None):
        super().__init__(parent)
        self.setWindowTitle("Knob Hub")
        self.details = details
        self.setMinimumWidth(480)
        layout = QVBoxLayout(self)
        layout.addWidget(QLabel("Something went wrong. The details are in the log."))
        box = QTextEdit()
        box.setReadOnly(True)
        box.setPlainText(details[-4000:])
        box.setMinimumHeight(160)
        layout.addWidget(box)
        row = QHBoxLayout()
        copy = QPushButton("Copy details")
        folder = QPushButton("Open log folder")
        close = QPushButton("Close")
        copy.clicked.connect(lambda: QApplication.clipboard().setText(self.details))
        folder.clicked.connect(self._open)
        close.clicked.connect(self.accept)
        row.addWidget(copy)
        row.addWidget(folder)
        row.addStretch(1)
        row.addWidget(close)
        layout.addLayout(row)

    def _open(self):
        from PySide6.QtGui import QDesktopServices
        from PySide6.QtCore import QUrl

        QDesktopServices.openUrl(QUrl.fromLocalFile(str(log_dir())))


class TaskThread(QThread):
    logged = Signal(str)
    failed = Signal(str)
    progressed = Signal(int)
    apply = Signal(object)

    def __init__(self, fn):
        super().__init__()
        self._fn = fn
        self.cancel_event = threading.Event()

    def cancel(self):
        self.cancel_event.set()
        log.info("cancel requested for %s", self.objectName() or "task")

    def run(self):
        try:
            self._fn(self)
        except HubError as exc:
            log.info("task stopped: %s", exc)
            self.failed.emit(str(exc))
        except Exception as exc:  # noqa: BLE001
            log.exception("task crashed")
            self.failed.emit(str(exc))


class ProgramCard(QFrame):
    clicked = Signal(object)

    def __init__(self, program: Program):
        super().__init__()
        self.program = program
        self.setObjectName("card")
        layout = QVBoxLayout(self)
        layout.setContentsMargins(18, 16, 18, 16)
        layout.setSpacing(8)
        top = QHBoxLayout()
        name = QLabel(program.name)
        name.setObjectName("title")
        top.addWidget(name)
        top.addStretch(1)
        self.installed = QLabel("")
        self.latest = QLabel(program.version)
        self.latest.setObjectName("badge")
        top.addWidget(self.installed)
        top.addWidget(self.latest)
        layout.addLayout(top)
        desc = QLabel(program.description)
        desc.setObjectName("desc")
        desc.setWordWrap(True)
        layout.addWidget(desc)
        self.button = QPushButton("Install")
        self.button.setObjectName("primary")
        self.button.clicked.connect(lambda: self.clicked.emit(self.program))
        layout.addWidget(self.button, alignment=Qt.AlignmentFlag.AlignLeft)

    def show_status(self, device: Device, busy: bool):
        status = program_status(device, self.program)
        self.button.setText(action_label(device, self.program))
        self.button.setEnabled(not busy)
        if status == "installed":
            self.installed.setText("Installed")
            self.installed.setObjectName("badge")
        elif status == "update available":
            self.installed.setText(f"On device {device.version}")
            self.installed.setObjectName("badgeWarn")
        elif status == "other program":
            self.installed.setText(device.id or "Other")
            self.installed.setObjectName("badgeWarn")
        else:
            self.installed.setText("Not identified")
            self.installed.setObjectName("badgeWarn")
        self.installed.style().unpolish(self.installed)
        self.installed.style().polish(self.installed)


class MainWindow(QMainWindow):
    def __init__(self, autostart: bool = True):
        super().__init__()
        self.setWindowTitle(f"Knob Hub {__version__}")
        self.setWindowIcon(app_icon())
        self.resize(860, 720)
        self.device = Device()
        self.manifest: Manifest | None = None
        self.manifest_base = DEFAULT_MANIFEST
        self.dark = True
        self._threads: list[TaskThread] = []
        self._busy = 0
        self.beat = time.monotonic()
        self._cards: list[ProgramCard] = []

        root = QWidget()
        root.setObjectName("root")
        self.setCentralWidget(root)
        outer = QVBoxLayout(root)
        outer.setContentsMargins(20, 18, 20, 18)
        outer.setSpacing(12)

        header = QFrame()
        header.setObjectName("header")
        h = QVBoxLayout(header)
        h.setContentsMargins(18, 16, 18, 16)
        row = QHBoxLayout()
        self.dot = QLabel()
        self.dot.setObjectName("dot")
        title = QLabel("Knob Hub")
        title.setObjectName("title")
        self.version_pill = QLabel(__version__)
        self.version_pill.setObjectName("badge")
        self.theme_btn = QPushButton("Light")
        self.theme_btn.clicked.connect(self.toggle_theme)
        license_btn = QPushButton("License")
        license_btn.clicked.connect(self.show_license)
        row.addWidget(self.dot, alignment=Qt.AlignmentFlag.AlignVCenter)
        row.addWidget(title)
        row.addWidget(self.version_pill)
        row.addStretch(1)
        row.addWidget(license_btn)
        row.addWidget(self.theme_btn)
        h.addLayout(row)
        self.device_label = QLabel("Looking for the board…")
        self.device_label.setObjectName("muted")
        self.device_label.setWordWrap(True)
        h.addWidget(self.device_label)
        ports = QHBoxLayout()
        self.port_box = QComboBox()
        self.port_box.setEditable(True)
        self.port_box.setMinimumWidth(280)
        self.port_box.setSizePolicy(QSizePolicy.Policy.Expanding, QSizePolicy.Policy.Fixed)
        refresh = QPushButton("Refresh")
        identify = QPushButton("Identify")
        self.retry_btn = QPushButton("Retry")
        load_file = QPushButton("Load file")
        factory = QPushButton("Restore factory")
        refresh.clicked.connect(self.scan_ports)
        identify.clicked.connect(self.identify)
        self.retry_btn.clicked.connect(self.retry)
        load_file.clicked.connect(self.choose_manifest)
        factory.clicked.connect(self.choose_factory)
        ports.addWidget(self.port_box, 1)
        ports.addWidget(refresh)
        ports.addWidget(identify)
        ports.addWidget(self.retry_btn)
        ports.addWidget(load_file)
        ports.addWidget(factory)
        h.addLayout(ports)
        outer.addWidget(header)

        self.notice = QLabel("")
        self.notice.setWordWrap(True)
        self.notice.setObjectName("muted")
        outer.addWidget(self.notice)

        scroll = QScrollArea()
        scroll.setWidgetResizable(True)
        self.card_host = QWidget()
        self.card_layout = QVBoxLayout(self.card_host)
        self.card_layout.setContentsMargins(0, 0, 0, 0)
        self.card_layout.setSpacing(12)
        self.card_layout.addStretch(1)
        scroll.setWidget(self.card_host)
        outer.addWidget(scroll, 1)

        self.progress = QProgressBar()
        self.progress.setRange(0, 100)
        self.progress.setValue(0)
        self.progress.setTextVisible(False)
        outer.addWidget(self.progress)
        self.progress_label = QLabel("Idle")
        self.progress_label.setObjectName("muted")
        outer.addWidget(self.progress_label)

        drawer = QFrame()
        drawer.setObjectName("drawer")
        d = QVBoxLayout(drawer)
        d.setContentsMargins(12, 8, 12, 8)
        toggle = QPushButton("Log")
        toggle.clicked.connect(self.toggle_log)
        d.addWidget(toggle, alignment=Qt.AlignmentFlag.AlignLeft)
        self.log_view = QPlainTextEdit()
        self.log_view.setReadOnly(True)
        self.log_view.setFixedHeight(120)
        d.addWidget(self.log_view)
        outer.addWidget(drawer)

        self.apply_theme()
        self._timer = QTimer(self)
        self._timer.timeout.connect(self._heartbeat)
        self._timer.start(250)
        if autostart:
            QTimer.singleShot(0, self.retry)

    def beat_age(self) -> float:
        return time.monotonic() - self.beat

    def _heartbeat(self):
        self.beat = time.monotonic()

    def show_license(self):
        path = notices_path()
        text = path.read_text(encoding="utf-8") if path.is_file() else (
            "See LICENSE, NOTICE, and THIRD_PARTY_NOTICES.md in https://github.com/kylekanderka/knob-hub"
        )
        dialog = QDialog(self)
        dialog.setWindowTitle("License and notices")
        dialog.resize(640, 480)
        layout = QVBoxLayout(dialog)
        layout.addWidget(QLabel("Kyle Kanderka's code is MIT. Other pieces keep their own licenses."))
        box = QPlainTextEdit()
        box.setReadOnly(True)
        box.setPlainText(text)
        layout.addWidget(box)
        close = QPushButton("Close")
        close.clicked.connect(dialog.accept)
        layout.addWidget(close, alignment=Qt.AlignmentFlag.AlignRight)
        dialog.exec()

    def toggle_theme(self):
        self.dark = not self.dark
        self.theme_btn.setText("Light" if self.dark else "Dark")
        self.apply_theme()
        log.info("theme %s", "dark" if self.dark else "light")

    def apply_theme(self):
        self.setStyleSheet(DARK if self.dark else LIGHT)

    def toggle_log(self):
        self.log_view.setVisible(not self.log_view.isVisible())

    def append_log(self, line: str):
        self.log_view.appendPlainText(line)

    def note(self, text: str):
        self.notice.setText(text)
        log.info("status %s", text)

    def current_port(self) -> str:
        text = self.port_box.currentText().strip()
        return text.split()[0] if text else ""

    def set_busy(self, busy: bool, label: str):
        self.progress_label.setText(label)
        self.retry_btn.setEnabled(not busy)
        for card in self._cards:
            card.show_status(self.device, busy)

    def _track(self, thread: TaskThread):
        self._threads = [item for item in self._threads if item.isRunning()]
        self._threads.append(thread)
        thread.logged.connect(self.append_log)
        thread.failed.connect(self._on_fail)
        thread.progressed.connect(self.progress.setValue)
        thread.apply.connect(lambda fn: fn())
        self._busy = getattr(self, "_busy", 0) + 1
        self.set_busy(True, "Working…")

        def done():
            self._busy = max(0, self._busy - 1)
            if self._busy == 0:
                self.set_busy(False, self.progress_label.text())

        thread.finished.connect(done)
        thread.start()

    def _on_fail(self, message: str):
        self.note(message)
        self.progress_label.setText(message)
        self._set_dot("#d4534a")

    def _set_dot(self, color: str):
        self.dot.setStyleSheet(f"background: {color}; border-radius: 6px;")

    def scan_ports(self):
        def work(thread: TaskThread):
            thread.logged.emit("Looking for the CH343 port…")
            ports = list_serial_ports(thread.cancel_event)

            def apply():
                self.port_box.clear()
                preferred = ""
                for device, label, is_pref in ports:
                    self.port_box.addItem(label, device)
                    if is_pref and not preferred:
                        preferred = device
                if preferred:
                    index = self.port_box.findData(preferred)
                    if index >= 0:
                        self.port_box.setCurrentIndex(index)
                    self.note(f"Found the board on {preferred}.")
                    self.identify()
                elif ports:
                    self.note("No CH343 (VID 1A86 PID 55D3) yet. Pick the COM port if it appears under another name.")
                    self._set_dot("#e0a100")
                else:
                    self.note("No COM port found. Plug in the knob board and press Retry.")
                    self._set_dot("#d4534a")

            thread.apply.emit(apply)

        thread = TaskThread(work)
        thread.setObjectName("ports")
        self._track(thread)

    def identify(self):
        port = self.current_port()
        if not port:
            self.note("No COM port selected.")
            return

        def work(thread: TaskThread):
            thread.logged.emit(f"Reading the banner on {port}…")
            device = read_banner(port, thread.cancel_event)

            def apply():
                self.device = device
                slot = device.slot or "unknown slot"
                self.device_label.setText(f"{device.id}   {device.version}   {slot}   layout {device.layout}")
                self._set_dot("#3dce7a")
                self.note(f"Connected to {device.id} {device.version}.")
                self._refresh_cards()

            thread.apply.emit(apply)

        thread = TaskThread(work)
        thread.setObjectName("identify")
        self._track(thread)

    def load_manifest(self, url: str | None = None, folder: str | None = None):
        def work(thread: TaskThread):
            if folder:
                path = Path(folder)
                thread.logged.emit(f"Reading local manifest {path}")
                data = json_load(path)
                from knobhub.logic import load_manifest as parse

                manifest = parse(data, base=str(path.parent))
            else:
                target = url or DEFAULT_MANIFEST
                thread.logged.emit(f"Fetching manifest (10s timeout)…")
                manifest, _base = fetch_manifest(target, timeout=10)

            def apply():
                self.manifest = manifest
                self.manifest_base = manifest.base
                self._rebuild_cards()
                self.note(f"{len(manifest.programs)} program(s) in the manifest.")

            thread.apply.emit(apply)

        thread = TaskThread(work)
        thread.setObjectName("manifest")
        self._track(thread)

    def choose_manifest(self):
        path, _selected = QFileDialog.getOpenFileName(self, "Manifest", "", "JSON (*.json)")
        if path:
            self.load_manifest(folder=path)

    def choose_factory(self):
        path, _selected = QFileDialog.getOpenFileName(self, "Factory image", "", "Flash image (*.bin)")
        if path:
            self.restore_factory_image(path)

    def retry(self):
        self.note("Checking the port and the manifest…")
        self.scan_ports()
        self.load_manifest(DEFAULT_MANIFEST)

    def _rebuild_cards(self):
        while self.card_layout.count() > 1:
            item = self.card_layout.takeAt(0)
            if item.widget():
                item.widget().deleteLater()
        self._cards = []
        if not self.manifest:
            return
        for program in self.manifest.programs:
            card = ProgramCard(program)
            card.clicked.connect(self.install)
            card.show_status(self.device, False)
            self.card_layout.insertWidget(self.card_layout.count() - 1, card)
            self._cards.append(card)

    def _refresh_cards(self):
        for card in self._cards:
            card.show_status(self.device, False)

    def install(self, program: Program):
        if not self.manifest:
            self.note("Load a manifest first.")
            return
        port = self.current_port()

        def work(thread: TaskThread):
            def line(text: str):
                thread.logged.emit(text)

            def progress(value: int):
                thread.progressed.emit(value)

            install_program(port, self.device, self.manifest, program, thread.cancel_event, line, progress)
            thread.logged.emit("Flash finished. Reading the banner again…")
            try:
                device = read_banner(port, thread.cancel_event)
            except HubError as exc:
                thread.logged.emit(str(exc))
                return

            def apply():
                self.device = device
                self.device_label.setText(f"{device.id}   {device.version}   {device.slot or 'slot'}   layout {device.layout}")
                self._set_dot("#3dce7a")
                self.progress.setValue(100)
                self.note(f"Now running {device.id} {device.version}.")
                self._refresh_cards()

            thread.apply.emit(apply)

        thread = TaskThread(work)
        thread.setObjectName("flash")
        self._track(thread)

    def restore_factory_image(self, path: str):
        port = self.current_port()
        answer = QMessageBox.warning(
            self,
            "Restore factory",
            "This writes the file at address 0. If the file covers 0x11000, saved Wi-Fi and settings are erased.",
            QMessageBox.StandardButton.Yes | QMessageBox.StandardButton.No,
        )
        if answer != QMessageBox.StandardButton.Yes:
            return

        def work(thread: TaskThread):
            restore_factory(port, path, thread.cancel_event, thread.logged.emit, thread.progressed.emit)
            thread.logged.emit("Factory image written.")

        thread = TaskThread(work)
        thread.setObjectName("factory")
        self._track(thread)


def notices_path() -> Path:
    if getattr(sys, "frozen", False):
        return Path(getattr(sys, "_MEIPASS")) / "THIRD_PARTY_NOTICES.md"
    return Path(__file__).resolve().parents[2] / "THIRD_PARTY_NOTICES.md"


def json_load(path: Path) -> dict:
    import json

    return json.loads(path.read_text(encoding="utf-8"))
