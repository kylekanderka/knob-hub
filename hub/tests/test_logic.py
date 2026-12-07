import struct
import unittest
import zlib

from knobhub.logic import (
    OTA0_ADDR,
    OTA1_ADDR,
    Device,
    Manifest,
    Program,
    action_label,
    app_offset,
    compare_version,
    load_manifest,
    needs_layout,
    ota_select,
    parse_banner,
    parse_ota_seq,
    program_status,
    resolve_url,
)


class LogicTest(unittest.TestCase):
    def test_banner(self):
        device = parse_banner("I (123) knob: KNOBAPP id=desk_radar ver=1.3.0 layout=1 slot=ota_0\n")
        self.assertIsNotNone(device)
        self.assertEqual(device.id, "desk_radar")
        self.assertEqual(device.version, "1.3.0")
        self.assertEqual(device.layout, 1)
        self.assertEqual(device.slot, "ota_0")

    def test_version(self):
        self.assertGreater(compare_version("1.3.0", "1.2.0"), 0)
        self.assertEqual(compare_version("1.3.0", "1.3.0"), 0)
        self.assertLess(compare_version("1.3.0", "1.10.0"), 0)

    def test_ota_crc(self):
        blob = ota_select(1)
        self.assertEqual(struct.unpack_from("<I", blob, 0)[0], 1)
        seq, ok = parse_ota_seq(blob[:32], None)
        self.assertTrue(ok)
        self.assertEqual(seq, 1)
        crc = struct.unpack_from("<I", blob, 28)[0]
        self.assertEqual(crc, zlib.crc32(blob[:4], 0xFFFFFFFF) & 0xFFFFFFFF)
        self.assertEqual(app_offset(1), OTA0_ADDR)
        self.assertEqual(app_offset(2), OTA1_ADDR)

    def test_layout_and_status(self):
        manifest = Manifest(1, None, None, [])  # type: ignore[arg-type]
        program = Program("desk_radar", "Desk", "", "1.3.0", "desk_radar.bin", "abc", min_bootloader=1, min_partition=1)
        self.assertTrue(needs_layout(Device(), manifest, program))
        self.assertFalse(needs_layout(Device(seen=True, layout=1), manifest, program))
        device = Device(seen=True, id="desk_radar", version="1.2.0")
        self.assertEqual(program_status(device, program), "update available")
        self.assertEqual(action_label(device, program), "Update")

    def test_resolve(self):
        base = "https://github.com/kylekanderka/knob-hub/releases/latest/download/manifest.json"
        self.assertEqual(
            resolve_url(base, "desk_radar.bin"),
            "https://github.com/kylekanderka/knob-hub/releases/latest/download/desk_radar.bin",
        )
        absolute = "https://github.com/kylekanderka/knob-hub/releases/download/v1.3.0/desk_radar.bin"
        self.assertEqual(resolve_url(base, absolute), absolute)

    def test_load_keeps_radar_version(self):
        manifest = load_manifest(
            {
                "layout_version": 1,
                "programs": [
                    {
                        "id": "desk_radar",
                        "name": "Desk Flight Radar",
                        "version": "1.3.0",
                        "app_bin_url": "desk_radar.bin",
                        "sha256": "abc",
                    }
                ],
            }
        )
        self.assertEqual(manifest.programs[0].version, "1.3.0")
        self.assertEqual(manifest.programs[0].id, "desk_radar")


if __name__ == "__main__":
    unittest.main()
