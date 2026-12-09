# Third-party notices

Kyle Kanderka's own desk_radar firmware and Knob Hub application code are
under the MIT License, copyright 2026 Kyle Kanderka. The text is `LICENSE`.

Other pieces keep their own licenses. This file is the inventory. The full
license texts that those licenses ask you to ship are in `licenses/`. None
of the Apache-2.0 components copied into this repository included a NOTICE
file of their own. `NOTICE` in this repository is the attribution file for
the Apache-2.0 code that was copied here.

This is not legal advice. It is the record of what the build actually uses,
checked against the repository, `dependencies.lock`, the linked
`desk_radar` map, and the Knob Hub 1.1 PyInstaller build.

## If you share or sell this

You can charge money for the software. MIT, Apache-2.0, and GPL all allow
that. Two limits matter:

- **adsb.fi data is personal and non-commercial.** The firmware's default
  feed is adsb.fi. Their published terms say the open data and the service
  are for personal, non-commercial use, and that you may not license, sell,
  rent, or lease any part of the data or the service. Selling the program
  does not give you, or a buyer, a right to use that feed commercially.
  Contact adsb.fi before any commercial use of their data. The device About
  screen cites adsb.fi and links to https://adsb.fi/ when that source is
  selected.
- **KnobHub.exe is a combination.** Kyle's Python is MIT. The executable
  also contains esptool, which is GPL-2.0-or-later, and Qt through PySide6,
  which is LGPL-3.0. GPL-2.0-or-later can be used under GPL-3.0, and that
  can be distributed together with LGPL-3.0 Qt. Anyone who receives the
  exe may use it under those terms. The corresponding source is this
  repository, plus the upstream projects named below. Do not add extra
  restrictions, and do not stop a recipient from replacing the Qt libraries.

The desk_radar firmware binary does not contain esptool or Qt.

## Flight data

No map tiles, airline databases, or airport databases are used.

| Source | What it is | Terms | What you must show |
| --- | --- | --- | --- |
| adsb.fi | Default live aircraft feed, `https://opendata.adsb.fi/` | Personal, non-commercial. 1 request/s. No warranty. Source: https://github.com/adsbfi/opendata | Cite adsb.fi and link to https://adsb.fi/. The radar shows `Data: adsb.fi` and the About screen shows the link. |
| adsb.lol | Optional feed, `https://api.adsb.lol/` | API and public data are ODbL 1.0. Commercial use of the database is allowed. Share-alike applies if you publicly distribute a database derived from it, not merely because the screen draws the aircraft. Source: https://www.adsb.lol/docs/open-data/api and https://github.com/adsblol/api | Attribute adsb.lol and name the ODbL. The About screen shows `Data: adsb.lol`, `ODbL 1.0`, and https://adsb.lol/. License: https://opendatacommons.org/licenses/odbl/1-0/ |
| readsb | Optional URL on the owner's own network | The owner's own receiver. No third-party data license is added by this project. | About shows `Data: readsb` and `Your local feed`. |

## Firmware linked into desk_radar

Checked from `build/desk_radar.map` for the 1.3.0 image: an object file from
the library is in the link, not merely named on a `LOAD` line. Versions are
from `dependencies.lock` (ESP-IDF 6.1.0).

| Component | Version | License | Copyright | Source |
| --- | --- | --- | --- | --- |
| ESP-IDF | 6.1.0 | Apache-2.0 | Espressif Systems (Shanghai) CO LTD | https://github.com/espressif/esp-idf |
| esp-extconn | 0.3.3 | Apache-2.0 | Espressif Systems (Shanghai) CO LTD | https://components.espressif.com/components/espressif/esp-extconn |
| esp_board_manager | 0.7.4 | Apache-2.0 | Espressif | https://components.espressif.com/components/espressif/esp_board_manager |
| esp_boards | 0.7.3 | Apache-2.0 | Espressif | https://components.espressif.com/components/espressif/esp_boards |
| waveshare_boards | 0.2.0 | Apache-2.0 | Waveshare | https://components.espressif.com/components/waveshare/waveshare_boards and https://github.com/waveshareteam/ESP32-P4-Knob-Touch-AMOLED-1.75 |
| esp_lcd_co5300 | 2.0.2 | Apache-2.0 | Espressif | https://components.espressif.com/components/espressif/esp_lcd_co5300 |
| esp_lcd_touch | 1.2.1 | Apache-2.0 | Espressif | https://components.espressif.com/components/espressif/esp_lcd_touch |
| esp_lcd_touch_cst9217 | 2.0.0 | Apache-2.0 | Waveshare | https://components.espressif.com/components/waveshare/esp_lcd_touch_cst9217 |
| esp_codec_dev | 2.0.0-beta5 | Apache-2.0 | Espressif | https://components.espressif.com/components/espressif/esp_codec_dev |
| esp_lvgl_adapter | 0.7.3 | Apache-2.0 | Espressif | https://components.espressif.com/components/espressif/esp_lvgl_adapter |
| esp_lv_fs | 1.0.1 | Apache-2.0 | Espressif | https://components.espressif.com/components/espressif/esp_lv_fs |
| esp_lv_decoder | 0.5.1 | Apache-2.0 | Espressif | https://components.espressif.com/components/espressif/esp_lv_decoder |
| esp_mmap_assets | 2.0.1 | Apache-2.0 | Espressif | https://components.espressif.com/components/espressif/esp_mmap_assets |
| button | 4.2.3 | Apache-2.0 | Espressif | https://components.espressif.com/components/espressif/button |
| knob | 1.1.0 | Apache-2.0 | Espressif | https://components.espressif.com/components/espressif/knob |
| cmake_utilities | 0.5.3 | Apache-2.0 | Espressif | Build tool only. Not in the flashed image. https://components.espressif.com/components/espressif/cmake_utilities |
| LVGL | 9.4.0 | MIT | Copyright (c) 2025 LVGL Kft | https://github.com/lvgl/lvgl |
| libpng | 1.6.59 | libpng license (zlib-style) | Copyright (c) 1995-2026 The PNG Reference Library Authors, and earlier authors named in `licenses/libpng.txt` | https://github.com/pnggroup/libpng |
| zlib | 1.4.0 (Espressif pack of zlib) | zlib license | (C) 1995-2026 Jean-loup Gailly and Mark Adler | https://github.com/madler/zlib |
| Montserrat | glyphs in LVGL 9.4 | SIL OFL 1.1 | Copyright 2011 The Montserrat Project Authors | https://github.com/JulietaUla/Montserrat |
| Font Awesome Free | glyphs embedded in the LVGL Montserrat font files used on the radar | SIL OFL 1.1 for the font files | Fonticons, Inc. | https://fontawesome.com/license/free |
| Mozilla CA certificate bundle | ESP-IDF bundle, Mozilla data dated 11 Feb 2026 | MPL-2.0 for `certdata.txt` | Mozilla contributors. Extracted via mk-ca-bundle. https://curl.se/docs/caextract.html | https://raw.githubusercontent.com/mozilla-firefox/firefox/refs/heads/release/security/nss/lib/ckfw/builtins/certdata.txt |
| Google Trust Services roots | PEM text in `main/gts_ca_pem.h` | Public CA certificates, not Kyle's code | Google Trust Services LLC | https://pki.goog/ |

`CONFIG_LV_USE_FREETYPE` is off. The linker map has no FreeType, JPEG,
QOI, or USB-host object files in the flashed image. Those components are
still downloaded because `esp_lvgl_adapter` and `esp_codec_dev` list them:

| Component | Version | License if you later enable it | Source |
| --- | --- | --- | --- |
| FreeType | 2.15.0 | FreeType License (FTL) or GPL. You must choose one. FTL is commercial-friendly and asks for a credit. GPL is not compatible with keeping the rest of the firmware proprietary. | https://freetype.org/license.html |
| esp_new_jpeg | 1.0.2 | Apache-2.0 | https://components.espressif.com/components/espressif/esp_new_jpeg |
| qoi | 0.20260529.0 | MIT, copyright 2022 Dominic Szablewski | https://github.com/phoboslab/qoi |
| usb and usb_host_uac | 1.6.1 and 1.5.1 | Apache-2.0 | https://components.espressif.com/components/espressif/usb |

Also listed in `dependencies.lock` but turned off in sdkconfig, and not
linked: `esp_io_expander`, `esp_lcd_panel_io_additions`, `esp_video`,
`led_strip`, `littlefs`. They are not in the flashed image.

## Code copied into this repository

| Path | Upstream | License | Note |
| --- | --- | --- | --- |
| `components/knob_board/` | Waveshare ESP32-P4-Knob-Touch-AMOLED-1.75 examples | Apache-2.0, copyright 2026 Waveshare | Modified by Kyle Kanderka, 2026. Header kept. |
| `components/knob_wireless/` | Same repo, `03_wifi` style coprocessor start | Apache-2.0, copyright 2026 Waveshare | Modified by Kyle Kanderka, 2026. Bluetooth left off. |
| `components/esp-extconn-idf6/trans_wifi.c` | espressif/esp-extconn 0.3.3 | Apache-2.0, copyright 2024 Espressif Systems (Shanghai) CO LTD | Modified by Kyle Kanderka, 2026, for the BSSID-before-auth fix. |

The Apache-2.0 text is `licenses/Apache-2.0.txt`.

## KnobHub.exe

Built with PyInstaller on Windows (`python -m PyInstaller`, onefile).
The packages below are what `hub/requirements.txt` installs and what
esptool 5.7.0 pulls in. PyInstaller's own bootloader is GPL-2.0 with an
exception that lets you use the bootloader to ship a program under a
different license. That exception does not cover esptool. esptool is
imported into the program.

| Package | License | Copyright / notes | Source |
| --- | --- | --- | --- |
| Python 3.12 | PSF License 2.0 | Python Software Foundation. https://docs.python.org/3/license.html | https://www.python.org/ |
| PySide6 and Qt 6 | LGPL-3.0 | The Qt Company and Qt contributors. PySide6 is the official Qt for Python binding. | https://www.qt.io/qt-licensing and https://doc.qt.io/qtforpython/ |
| shiboken6 | LGPL-3.0 | Ships with PySide6 | https://www.qt.io/ |
| esptool 5.7.0 | GPL-2.0-or-later | Copyright 2014-2025 Fredrik Ahlberg, Angus Gratton, Espressif Systems (Shanghai) CO LTD, and other contributors. SPDX header on `esptool/__init__.py`. | https://github.com/espressif/esptool |
| pyserial | BSD-3-Clause | Copyright Chris Liechti | https://github.com/pyserial/pyserial |
| click | BSD-3-Clause | Copyright Pallets | https://github.com/pallets/click |
| rich | MIT | Copyright Will McGugan | https://github.com/Textualize/rich |
| rich-click | MIT | Copyright Phil Ewels and contributors | https://github.com/ewels/rich-click |
| cryptography | Apache-2.0 or BSD-3-Clause | Copyright pyca | https://github.com/pyca/cryptography |
| cffi | MIT | Copyright Armin Rigo and Maciej Fijalkowski | https://cffi.readthedocs.io/ |
| pycparser | BSD-3-Clause | Copyright Eli Bendersky | https://github.com/eliben/pycparser |
| PyYAML | MIT | Copyright Kirill Simonov | https://pyyaml.org/ |
| reedsolo | MIT or public domain, at the copyright holder's choice | Copyright 2012 Tomer Filiba | https://github.com/tomerfiliba/reedsolomon |
| Pygments | BSD-2-Clause | Copyright Georg Brandl and contributors | https://pygments.org/ |
| markdown-it-py | MIT | Copyright ExecutableBookProject | https://github.com/executablebooks/markdown-it-py |
| mdurl | MIT | Copyright Vitaly Puzrin and markdown-it contributors | https://github.com/executablebooks/mdurl |
| websockets | BSD-3-Clause | Copyright Aymeric Augustin | https://github.com/python-websockets/websockets |
| intelhex | BSD-3-Clause | Copyright Alexander Belchenko | https://github.com/python-intelhex/intelhex |
| esp-pylib | Apache-2.0 | Espressif helper used by esptool 5 | https://github.com/espressif/esptool |
| PyInstaller bootloader | GPL-2.0 with a special exception for using the bootloader | The exception is in PyInstaller's COPYING.txt | https://github.com/pyinstaller/pyinstaller |

The hub icon is drawn in the program. It is not a third-party icon.

## Full license texts

These files are part of this notice and are included in the repository
and in the GitHub release:

- `licenses/Apache-2.0.txt`
- `licenses/GPL-2.0.txt`
- `licenses/LGPL-3.0.txt`
- `licenses/MPL-2.0.txt`
- `licenses/OFL-1.1.txt` (Montserrat copyright is at the top of that file)
- `licenses/libpng.txt`
- `licenses/zlib.txt`

LVGL's MIT license, from LVGL 9.4 `LICENCE.txt`:

```
MIT licence
Copyright (c) 2025 LVGL Kft

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

QOI, if you later enable that decoder, is MIT, copyright (c) 2022 Dominic
Szablewski. The same MIT terms apply, with that copyright line.
