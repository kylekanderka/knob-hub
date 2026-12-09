# Desk flight radar

ESP-IDF firmware for the Waveshare **ESP32-P4-Knob-Touch-AMOLED-1.75B**. It draws a north-up radar of live aircraft around a home position on the 1.75 inch, 466×466 round AMOLED.

The board support is the vendor `knob_board` / `knob_wireless` components (Apache-2.0, copied from [ESP32-P4-Knob-Touch-AMOLED-1.75](https://github.com/waveshareteam/ESP32-P4-Knob-Touch-AMOLED-1.75)). Pin maps and the display, touch, and SDIO coprocessor init come from that package's board definition `esp32_p4_knob_touch_amoled_1_75`, not from guessed GPIOs. The examples and this project target **ESP-IDF v6.1**.

## What it does

- Dark AMOLED radar: three range rings, 30° ticks, N/E/S/W, a home marker, altitude-coloured aircraft, and up to six callsign / altitude labels.
- The knob changes range and stops at the ends. Steps are 5 / 10 / 25 / 50 / 100 / 200 km, or 3 / 5 / 15 / 25 / 50 / 100 nm. Default is 25 km.
- Tap a blip to select it. Tap it again for the detail card. Tap empty space to clear the selection. Double-tap (two taps within 300 ms) cycles aircraft by distance. A 1 second press opens settings.
- The knob is two direction switches (GPIO20 falls once per clockwise detent, GPIO21 once per counterclockwise detent). It is not a quadrature encoder and it has no push switch. BOOT and PWR are not used.
- Default feed is [adsb.fi](https://adsb.fi/) open data, polled every 10 s (never faster than 5 s). [adsb.lol](https://api.adsb.lol/docs) is optional, with key tiers of 180 / 90 / 12 s. A LAN readsb `aircraft.json` URL is a third option.
- Between polls, blips are dead-reckoned from ground speed and track for at most one poll interval plus 5 s.
- First boot opens a SoftAP captive portal (`Radar-Setup` / `radar-setup`) at `http://192.168.4.1`. Nothing in the source is your home Wi-Fi password. Hold is not required: settings has a **Wi-Fi setup** row that opens the portal again.

Home defaults to Innisfail, Alberta (52.03 N, 113.95 W) until the portal saves a position.

## adsb.fi terms

Checked against [adsbfi/opendata](https://github.com/adsbfi/opendata/blob/main/README.md) (the published open-data README):

- Personal, non-commercial use only. Do not sell or license the data.
- Public endpoints are limited to **1 request per second**. There is no daily cap in that README. Feeder snapshot access is separate and is not used here.
- HTTP 400, 401, 403, 404, and 429 count toward abuse protection. This firmware waits a full poll after errors, and on 429 it waits for `Retry-After` (or 60 s if the header is missing or not a number of seconds).
- You must cite adsb.fi and link to the home page. While adsb.fi is the source, the radar shows `Data: adsb.fi`, and About shows that line plus `https://adsb.fi/`.
- The v3 point call is `https://opendata.adsb.fi/api/v3/lat/{lat}/lon/{lon}/dist/{nm}` with `dist` up to 250 nm. The radius is `ceil(range_km / 1.852)`, the same value adsb.lol uses on `/v2/point/{lat}/{lon}/{radius}`.

adsb.lol, when selected, sends an optional `x-api-key` header. With no key the poll is 180 s (500 requests/day/IP). An adhoc key is 90 s (1,000/day). A feeder key is 12 s (7,200/day). A missing key falls back to 180 s.

## Build

The vendor examples were built with ESP-IDF **v6.1**. Other releases are untested.

```bash
# Install once. The tools target is esp32p4.
git clone --depth 1 --branch v6.1 --recursive https://github.com/espressif/esp-idf.git
cd esp-idf
./install.sh esp32p4
. ./export.sh

cd /path/to/this/repo
idf.py set-target esp32p4
idf.py build
```

`idf.py build` downloads the Waveshare board pack, `esp_board_manager`, `esp_lvgl_adapter`, LVGL 9.4, the CO5300 and CST9217 drivers, and `esp-extconn`. The first configure needs network access to components.espressif.com.

Host-side checks (no device, no IDF) cover the projection, ring labels, dead reckoning, and JSON parser:

```bash
gcc -Wall -Wextra -O2 -o /tmp/test_radar tools/test_host.c main/radar_geo.c main/adsb_parse.c -I main -lm
/tmp/test_radar
```

## Knob Hub

Version 1.3.0 is program `desk_radar` on a shared two-slot layout (`ota_0` at `0x20000`, `ota_1` at `0x620000`, `otadata` at `0x18000`). NVS stays at `0x11000`, so this migration keeps saved Wi-Fi, theme, and home.

One-time flash from the older single-app firmware. Use the CH343 USB plug (VID `1A86`, PID `55D3`). Do not pass `--erase-all`.

```bat
esptool.exe --chip esp32p4 --port COM5 --baud 921600 write-flash --flash-mode dio --flash-freq 80m --flash-size 32MB 0x2000 bootloader.bin 0x10000 partition-table.bin 0x18000 ota_data_initial.bin 0x20000 desk_radar.bin
```

`release/radar_merged.bin` written at `0x0` pads `0xFF` through the NVS sector and erases saved settings. Use the four-file command above.

Knob Hub 1.1 is `KnobHub.exe` on the latest release. It is one Windows program. Serial, downloads, and esptool run on background workers with timeouts, so the window stays usable when the board is missing or the network is down. Press Retry after plugging the board in or coming back online. Logs, including a stack dump if the window stops pumping for more than 5 seconds, go to `%LOCALAPPDATA%\KnobHub\logs\knobhub.log`.

The hub reads `KNOBAPP id=desk_radar ver=1.3.0 layout=1` and installs from:

`https://github.com/kylekanderka/knob-hub/releases/latest/download/manifest.json`

That manifest still lists desk_radar 1.3.0. Load file opens a manifest that sits next to its `.bin` files. Install writes the other OTA slot, or the bootloader and partition table only when `min_bootloader` / `min_partition` is newer than the layout the board reports. Restore factory writes a full image you pick, at address 0, and will erase NVS if that image covers `0x11000`.

On the radar, long-press Settings, then Updates. Daily check is off until the setup page or the Auto-check row turns it on. The manifest URL can be changed on the setup page. Home Wi-Fi passwords and coordinates are stored only in NVS and are not in this repo.

## License

Kyle Kanderka's desk_radar firmware and Knob Hub code are MIT, copyright 2026. See `LICENSE`.

Waveshare and Espressif code that was copied into this repo stays Apache-2.0. Those copyright headers are still in the files. `NOTICE` and `THIRD_PARTY_NOTICES.md` list every third-party piece that is actually linked or bundled, with the full license texts in `licenses/`.

adsb.fi open data is personal and non-commercial. Do not sell or rent that data or that service. adsb.lol's API and public data are under the Open Database License (ODbL) 1.0; the About screen names adsb.lol and the ODbL when that source is selected. KnobHub.exe also includes esptool (GPL-2.0-or-later) and Qt via PySide6 (LGPL-3.0). You may charge for a copy. Recipients still get the rights in those licenses, including the source in this repository.

## Flash

Use the USB-C plug orientation that connects the CH343P (the other orientation is the ESP32-P4 USB 2.0 port and will not flash). If the chip does not enter download mode, hold BOOT, tap reset or re-plug USB, and release BOOT.

`release/` contains the 1.3.0 pieces and `flash_offsets.txt`.

The image header is **DIO**, 80 MHz, 32 MB. `sdkconfig` selects the QIO menu option, but ESP-IDF v6.1 recorded `CONFIG_ESPTOOLPY_FLASHMODE="dio"` and `esptool image-info` reports DIO on the bootloader. Flash with DIO so the header matches the file. The factory demo uses DIO as well.

## First-time setup

1. Flash the image and open the serial log at 115200 baud if you want the coprocessor MAC and HTTP status.
2. The screen shows the setup network: SSID `Radar-Setup`, password `radar-setup`, then `192.168.4.1`.
3. Join that network from a phone (2.4 GHz only) and open the page. If the phone asks to sign in to the network, that is the captive portal.
4. Enter the home Wi-Fi SSID and password, latitude, longitude, and data source. adsb.fi seconds must be 5–10 (default 10). For adsb.lol, pick a key tier and paste a key only if you have one. A blank password or key keeps the previous saved value. `-` in the key field clears it.
5. Save. The radar joins the home network. If it cannot, the setup AP comes back and the screen says the join failed.
6. Turn the knob for range. Long-press the glass for one second to open settings, including **Wi-Fi setup**.

Night dim uses a fixed UTC offset (default −7, Mountain Standard Time, no automatic daylight-saving shift). Set the offset on the setup page.

## Restore the factory firmware

Waveshare publishes a merged factory image in the product repo:

`firmware/ESP32-P4-Knob-Touch-AMOLED-1.75_FactoryOnly_20261103.bin`

From their `firmware/README.md`, a full flash erases saved settings (including this radar's Wi-Fi and home position):

```bat
esptool.exe --chip esp32p4 --port COM5 erase-flash
esptool.exe --chip esp32p4 --port COM5 --baud 921600 write-flash --flash-mode dio --flash-freq 80m --flash-size 32MB 0x0 ESP32-P4-Knob-Touch-AMOLED-1.75_FactoryOnly_20261103.bin
```

The factory file is written at `0x0` as well. Both that file and this radar image use DIO.

## What was verified

- ESP-IDF v6.1 configure and `idf.py build` completed in this environment, and `esptool merge-bin` produced `release/radar_merged.bin`.
- Host tests passed for radius rounding, ring labels, the flat-earth projection, dead reckoning, and a sample `ac` payload (callsign trim, ground altitude, emergency squawk, `seen_pos` older than 30 s dropped).
- adsb.fi's public README was read for the 1 request/s limit, the personal-use terms, the credit requirement, and the v3 URL. A single small live response was used only to confirm the JSON uses `ac` and the same field names as adsb.lol.
- The knob, display, touch, and coprocessor pins were checked against the vendor wiki and the `07_limit_switches`, `03_wifi`, `11_display_touch`, and `15_lvgl_demo_v9` examples. GPIO20 / GPIO21 are direction switches with pull-ups and a 2 ms settle. PWR is GPIO2 on the AXP2101 and is not read. BOOT is not read.

## Not verified on the device

There is no board in this environment. These still need a desk test:

- MIPI-DSI / CO5300 init and brightness (`0x51`) through the vendor board manager.
- CST9217 touch coordinates, the 300 ms double-tap, and the 1 s long-press.
- That each knob detent produces one event after the 2 ms low-level check. A pulse shorter than 2 ms would be ignored.
- SDIO bring-up of the ESP32-D0WD-V3, STA join, SoftAP, and the DNS captive portal on a particular phone.
- HTTPS to both APIs with the IDF certificate bundle, including a real 429 and `Retry-After`.
- That the round bezel hides everything outside r = 228, and that the burn-in shift does not clip cardinals.

## Risks

- Query radius follows the **current** range, so widening the range shows the extra aircraft on the next poll, not instantly.
- At most 96 aircraft are kept (the nearest), and at most 48 are drawn. A busier sky than Innisfail will drop the farther ones.
- adsb.fi 4xx responses count as abuse. A bad URL or a radius the server rejects will back off, but repeated misconfiguration can still get the IP restricted.
- The setup AP password is in the firmware and on the screen. It is not your home password. Home credentials are stored in NVS in the clear, which is normal for ESP-IDF Wi-Fi and means `erase-flash` or a full factory restore deletes them.
- Night dim will not run until SNTP has set the clock, and the UTC offset does not follow daylight saving.
- `esp-extconn` uses LDO4. This firmware does not mount the microSD card, so it does not fight that rail. Do not add an SD mount that also claims LDO4 without the vendor's independent-power override.
- Bluetooth is left off. The app does not use it, and opening it on the coprocessor makes STA start refuse to run unless modem sleep is enabled. STA uses `WIFI_PS_MIN_MODEM`.
- The coprocessor is the same `esp-extconn` 0.3.3 path as the vendor `03_wifi` example and the factory image. It has no separate flashed slave firmware: GPIO6 (BOOT) is held low, GPIO54 (ENABLE) is pulsed, and the driver downloads its image over SDIO (slot 1, CLK 18, CMD 19, D0–D3 14–17). On ESP-IDF v6 the host library no longer sends the BSSID before authentication, so the coprocessor drops the AP's auth replies (reason 2, `AUTH_EXPIRE`). The factory `trans_wifi.c` fix is applied on top of 0.3.3. Country is `CA`, channels 1–13, policy auto, set before start. `esp_wifi_set_max_tx_power(84)` runs after start, after a scan, and after the address arrives. The hosted stack does not report TX power (a readback of 0 is logged as unsupported) and the country record may stay at 9 dBm; the join still uses the requested power. After `IP_EVENT_STA_GOT_IP` the STA netif is the default route. If DHCP supplies no DNS, the firmware uses 1.1.1.1 and 8.8.8.8. The first aircraft fetch waits until `getaddrinfo` returns an IPv4 address. A one-shot `http://example.com` GET is logged at that point. SNTP uses `pool.ntp.org` and the radar shows the local clock once the year is 2024 or later. Certificate expiry checks stay off, so HTTPS does not depend on that clock. `-0x3000` is mbedTLS `X509_FATAL_ERROR` from the CA-bundle callback. The aircraft client does not use that bundle. It trusts embedded PEMs for GTS Root R4, GTS Root R1, and the WE1 intermediate. SHA-384, SHA-512, secp256r1, secp384r1, and ECDSA verify are enabled. A failed handshake logs `mbedtls_strerror`, `mbedtls_x509_crt_verify_info`, and the peer subject/issuer chain. If verification still fails, that poll retries once with verification skipped and logs `INSECURE TLS fallback`; the next poll tries the certificates again. Plain `http://opendata.adsb.fi` only redirects to HTTPS. A full scan runs once at boot and then at most every 60 s, waiting on `SCAN_DONE`. The setup page lists those exact SSIDs. A saved name that differs only by case is replaced with the scanned spelling.
- A `write-flash` of `radar_merged.bin` at `0x0` does **not** keep NVS. The raw merged file is one contiguous image with `0xFF` padding through the NVS partition at `0x11000`, and esptool erases every sector it writes. Saved Wi-Fi and home position are wiped. To keep them, flash the three pieces and leave `0x11000` alone:

```bat
esptool.exe --chip esp32p4 --port COM5 --baud 921600 write-flash --flash-mode dio --flash-freq 80m --flash-size 32MB 0x2000 bootloader.bin 0x10000 partition-table.bin 0x20000 desk_radar.bin
```

The partition table occupies only the `0x10000` sector. NVS starts at `0x11000`. The app starts at `0x20000`. That command does not erase the `radar` NVS namespace.
- Burn-in shift moves the rings, ticks, labels, home marker, status bar, and the adsb.fi credit by ±2 px. Blips stay on the geographic projection, so the home marker and a blip can disagree by those 2 px.
