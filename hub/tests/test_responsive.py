"""The window must keep painting while serial and HTTP work is in flight."""

import os
import threading
import time
import unittest

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

from PySide6.QtWidgets import QApplication

from knobhub.window import MainWindow, TaskThread
from knobhub.workers import HubError, read_banner


class ResponsiveTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.app = QApplication.instance() or QApplication([])

    def test_window_pumps_while_worker_blocks(self):
        window = MainWindow(autostart=False)
        window.show()
        beats = []

        def blocked(thread: TaskThread):
            thread.logged.emit("blocking worker")
            time.sleep(1.2)

        thread = TaskThread(blocked)
        window._track(thread)
        end = time.monotonic() + 1.5
        while time.monotonic() < end:
            self.app.processEvents()
            beats.append(window.beat)
            time.sleep(0.05)
        thread.wait(2000)
        self.assertGreater(len(beats), 8)
        self.assertGreater(beats[-1], beats[0])
        self.assertLess(window.beat_age(), 1.0)
        window.close()

    def test_missing_port_is_fast_and_friendly(self):
        started = time.monotonic()
        with self.assertRaises(HubError) as caught:
            read_banner("/dev/knobhub-does-not-exist", threading.Event())
        self.assertLess(time.monotonic() - started, 4.0)
        self.assertIn("not there", str(caught.exception).lower())

    def test_banner_from_a_slow_port_does_not_stop_the_ui(self):
        import pty

        master, slave = pty.openpty()
        name = os.ttyname(slave)
        window = MainWindow(autostart=False)
        window.show()

        def writer():
            time.sleep(0.4)
            os.write(master, b"noise\nKNOBAPP id=desk_radar ver=1.3.0 layout=1 slot=ota_0\n")

        threading.Thread(target=writer, daemon=True).start()
        found = {}

        def work(thread: TaskThread):
            found["device"] = read_banner(name, thread.cancel_event)

        thread = TaskThread(work)
        window._track(thread)
        end = time.monotonic() + 4
        ticks = 0
        while time.monotonic() < end and thread.isRunning():
            self.app.processEvents()
            ticks += 1
            time.sleep(0.05)
        thread.wait(2000)
        os.close(master)
        os.close(slave)
        self.assertGreater(ticks, 5)
        self.assertEqual(found["device"].id, "desk_radar")
        self.assertEqual(found["device"].version, "1.3.0")
        window.close()

    def test_offline_manifest_times_out_without_freezing(self):
        import socket

        from knobhub.workers import fetch_manifest

        sock = socket.socket()
        sock.bind(("127.0.0.1", 0))
        sock.listen(1)
        port = sock.getsockname()[1]
        window = MainWindow(autostart=False)
        window.show()
        result = {}

        def work(thread: TaskThread):
            try:
                fetch_manifest(f"http://127.0.0.1:{port}/manifest.json", timeout=2)
            except HubError as exc:
                result["error"] = str(exc)

        thread = TaskThread(work)
        window._track(thread)
        ticks = 0
        end = time.monotonic() + 4
        while time.monotonic() < end and thread.isRunning():
            self.app.processEvents()
            ticks += 1
            time.sleep(0.05)
        thread.wait(3000)
        self.assertGreater(ticks, 5)
        self.assertIn("offline", result["error"].lower())
        self.assertIn("retry", result["error"].lower())
        window.close()
        sock.close()


if __name__ == "__main__":
    unittest.main()
