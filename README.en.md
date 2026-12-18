[中文](README.md) · [**English**](README.en.md)

# Cloud-Connected Smart Alarm Clock and Local Control Gateway Based on ESP32-S3

> BSc Final Year Project · SWJTU-Leeds Joint School · 2026–2027
> 基于 ESP32-S3 的云端互联智能闹钟与本地控制网关

The project integrates a smart alarm clock and a room-control gateway on an ESP32-S3, with a hardware budget of **CNY 300**. Users configure alarms from a mobile H5 client. The design aims to ring locally during network outages, switch a 12 V lamp through a relay, and control an air conditioner over infrared.

**Current status**: the display UI, NVS alarm storage, H5 editor and cloud MQTT prototype are in place. Weather requests and MQTT I/O run in background tasks, and the firmware builds successfully. Revision reconciliation is implemented. Hardware fault tests and due-time ringing are pending.

## Scoping objectives and progress

| Objective | Acceptance target | Current status |
|---|---|---|
| A · Fault behaviour | By week 22, run a 24-hour network outage and a power-failure test covering the client, cloud and device | Firmware distinguishes Wi-Fi loss while powered from an offline cold boot. Fault testing is pending |
| B · Hardware and cost | By week 8, build the ESP32-S3, display, audio, button, infrared, relay and power platform within CNY 300 | Display and relay-control code are in place. Audio, button and infrared integration and actual cost verification are pending |
| C · Local alarms and sync | By week 16, mirror the schedule in NVS, reconcile revisions and verify recovery from repeated power cuts over seven consecutive days | NVS storage and the next-alarm preview are implemented. Reconciliation is ready for integration testing. Triggering and audio are pending |
| D · Cloud and H5 | Deploy on a 2 GB server with a mobile H5 client by week 19. By week 26, verify p95 command latency below 2 seconds over a mobile network and at least 99% availability over seven days | Nginx configuration, FastAPI, SQLite, a Mosquitto setup script and the H5 client are in the repository. MQTT TLS deployment and performance validation are pending |
| E · Air-conditioner infrared | By week 26, use an open-source IR library to control mode, temperature, fan speed and swing on at least three of four lab brands | Commands and UI state are in place. Physical IR transmission and model-specific validation are pending |
| F · System evaluation | By week 30, measure latency, timekeeping error, network-loss behaviour, gesture recognition, IR range, relay endurance and standby power | Network and power-loss checks are documented. Measurements and the evaluation report are pending |

Availability is the share of minute-spaced test commands acknowledged by the device within 10 seconds. Deliverables include a physical prototype, schematics, wiring diagrams and a bill of materials, firmware with build and test instructions, the backend and H5 client, an evaluation data set and report, the dissertation and a demonstration video.

## Architecture

```
Mobile H5 ──HTTPS/REST──> Nginx ──> FastAPI ──> SQLite
                                     │
                                     └──MQTT/TLS──> Mosquitto
                                                           │
                                               ┌───────────┴───────────┐
                                               │      ESP32-S3         │
                                               │  net / core / ui       │
                                               └───────────┬───────────┘
                                                           │
                         ┌──────────┬──────────┬───────────┼──────────┬──────────┐
                       TFT      button     speaker      IR Tx/Rx    relay    12 V lamp
```

Design principles:

1. The cloud stores the schedule and sends a complete copy to device NVS. The payload carries a revision field. Revision reconciliation runs on reconnect.
2. Weather HTTP and MQTT run in worker tasks. Queues hand off data to the main loop, which owns the clock display, alarm data, UI and peripherals.
3. **Single source of truth**: pins live in `include/pins.h`, the protocol in `docs/protocol.md`, wiring in `docs/hardware.md`.

## Bill of Materials

The estimated total below is CNY 273. Actual cost will be checked against purchase and assembly records. The relay demonstration uses a 12 V LED lamp.

| Item | Model / spec | Qty | Price (CNY) | Purpose |
|---|---|---|---|---|
| MCU | ESP32-S3 DevKitC-1 N16R8 (16 MB flash / 8 MB PSRAM) | 1 | 55 | Main controller + Wi-Fi |
| Display | 2.4" ILI9341 240×320 SPI | 1 | 35 | Time / weather |
| Audio amp | MAX98357A I2S | 1 | 12 | Ringtone |
| Speaker | 4 Ω 3 W | 1 | 8 | Sound |
| Relay | 1-channel 5 V, active-high, 10 A contacts | 1 | 10 | Lamp switching |
| LED lamp | 12 V 3 W E27 bulb + holder | 1 | 15 | Controlled load |
| IR receiver | VS1838B | 1 | 1.5 | Learning remote codes |
| IR emitter | 940 nm LED + S8050 | 1 | 3.5 | Air-conditioner control |
| Button | 6×6 tactile | 1 | 1 | Top button |
| Power | 5 V/3 A + 12 V/1 A | 2 | 37 | Logic / lamp |
| Perfboard, terminals, jumpers | — | 1 set | 45 | Assembly |
| Enclosure | 3D printed or acrylic | 1 | 50 | Mechanical |

### Pin assignment

| Function | GPIO | Notes |
|---|---|---|
| TFT CS / DC / RST | 10 / 8 / 9 | SPI |
| TFT MOSI / SCK / MISO | 11 / 12 / 13 | 27 MHz |
| TFT backlight | 7 | Via S8050, or tied to 3.3 V |
| Top button | 1 | Internal pull-up, active low |
| IR receive / transmit | 2 / 21 | Transmit via S8050 |
| Relay | 14 | Active high |
| Buzzer (optional) | 15 | — |

> Reserved / forbidden: GPIO 26–37 (flash/PSRAM), 0/3/45/46 (strapping), 19/20 (USB), 43/44 (UART).

## Repository Layout

```
alarm-clock/
├── README.md                     # Chinese README
├── README.en.md                  # this file
├── .gitignore
│
├── docs/                         # documentation and thesis material
│   ├── protocol.md               # MQTT topics and JSON fields (single source)
│   ├── hardware.md               # wiring tables, power budget, photos
│   └── notes/                    # weekly notes, reused when writing the thesis
│
├── firmware/                     # PlatformIO project
│   ├── platformio.ini
│   ├── boards/                   # custom N16R8 board definition
│   ├── include/
│   │   ├── pins.h                # single source for pin numbers
│   │   ├── config.h              # constants and defaults
│   │   └── secrets.example.h     # template for local connection settings
│   ├── src/
│   │   ├── main.cpp              # setup, main loop and UI updates
│   │   ├── core/                 # alarm storage, holidays and settings
│   │   ├── net/                  # Wi-Fi, MQTT, weather and configuration
│   │   └── ui/                   # presentation: pages / widgets
│   ├── lib/                      # reusable libraries written for this project
│   └── test/                     # test directory, currently documentation only
│
├── server/                       # Tencent Cloud backend
│   ├── app.py                    # FastAPI: devices, alarms, auth, weather proxy
│   ├── asr.py                    # Tencent Cloud ASR client
│   ├── intent.py                 # rule-based intent parser
│   └── ...
│
├── web/                          # mobile H5
│   ├── index.html
│   ├── login.html
│   ├── app.js
│   └── style.css
│
└── deploy/                       # server deployment
    ├── alarm.service             # systemd unit (uvicorn on 127.0.0.1:8001)
    ├── deploy.sh                 # release + symlink + health check + rollback
    ├── install_mosquitto.sh      # broker, password file, listener
    ├── install_ops.sh            # backup timer, log rotation
    └── nginx-alarm.conf          # BT panel reverse-proxy snippet
```

The main loop owns the display, relay and alarm data. Queues transfer weather results and MQTT messages across tasks.

## Getting Started

Use PlatformIO Core or the VS Code PlatformIO extension. The first build downloads the board toolchain and libraries.

```sh
cd firmware
cp include/secrets.example.h include/secrets.h
pio run
pio run -t upload
pio device monitor
```

Skip the copy if `secrets.h` already exists. Enter the 2.4 GHz Wi-Fi settings. MQTT defaults to disabled. Use a broker hostname with a trusted certificate on port 8883. Use native USB and send v for diagnostics. Set WEB_PASSWORD to enable the local configuration page for admin. See the [deployment notes](deploy/README.md#七端口).

PlatformIO automatically detects a serial port. When several devices are connected, use `pio device list`, then specify a port with `pio run -t upload --upload-port <port>` or `pio device monitor --port <port>`. The monitor runs at 115200 baud. Hold BOOT and retry if the board fails to enter upload mode.

The project uses `espressif32@6.5.0`, the custom `esp32-s3-n16r8` board definition and `partitions.csv`.

### Network and power-loss checks

| Scenario | Expected firmware behaviour | Hardware check |
|---|---|---|
| Wi-Fi is lost after time sync and power stays on | The device clock keeps running and the next-alarm preview remains available | Disable Wi-Fi and record the clock error after 24 hours |
| Wi-Fi stays up while the weather proxy or broker is unresponsive | The clock and local pages remain responsive while weather or remote control is unavailable | Make each endpoint unresponsive in turn and watch the clock and local navigation |
| Cold boot without Wi-Fi after full power removal | NVS can supply the saved schedule. The clock and preview show placeholders until time is valid. A reachable MQTT broker can receive `time_valid: false` | Save an alarm, remove power, and reboot without Wi-Fi. Check the placeholders and alarm list, then restore Wi-Fi and check time sync |
| On-time ringing after an offline cold boot | Requires a time source that survives full power loss and local ringing logic | Fit a battery-backed RTC before testing an offline restart and scheduled ringing |

## Protocol

The web client uses HTTPS/REST and the device uses MQTT over TLS. Topics use the prefix `alarm/<device_id>/`, followed by `cmd`, `ack`, `state` or `online`. The server sends a complete schedule with `alarm.sync`. See the [protocol notes](docs/protocol.md) for message fields and planned behaviour.

## Next steps

1. Trigger a fixed ringtone when an alarm is due, stop it with one button press, and measure when it actually sounds with the network disconnected.
2. Verify NVS acknowledgements and revision reconciliation on reconnect. Test offline edits, stale reports, deletion and power-loss recovery.
3. Verify mode, temperature, fan speed and swing on one air conditioner, then extend coverage to the target number of brands.
4. Collect mobile-network latency, seven-day availability and the remaining evaluation data for the dissertation.

Voice and OTA are optional follow-on features. The current voice prototype covers the backend and simulator. On-device recording is pending.

## Two remotes

| Name | URL | Purpose |
|---|---|---|
| `origin` | `git@github.com:LiuWTQAQ/alarm-clock.git` | GitHub, backup and showcase |
| `gitee` | `git@gitee.com:LiuWT-Yoshino/alarm-clock.git` | the Tencent Cloud server pulls from here |

Both must stay in sync, otherwise you get commits that exist on Gitee but not on GitHub. Daily workflow:

```bash
git add -A && git commit -m "..." && git sync   # pushes to both remotes
```

`git sync` is a repository-local alias (push origin, then push gitee); the nightly auto-commit script pushes to both as well.

## Conventions

- **Commits**: one logical change per commit, message `feat/fix/docs/chore(scope): description`; tag milestones (`v0.2-display`).
- **Branches**: `main` always compiles; feature work in `feat/xxx`, self-tested before merge.
- **Code**: snake_case file names, `#pragma once` in headers, constants in `config.h`, no magic numbers.
- **Dependencies**: after adding a `lib_deps` entry run `PlatformIO: Rebuild IntelliSense Index`.
- **Secrets**: `secrets.h` and `.env` never enter the repository.

## FAQ

**Q1 White or garbled screen?**
Check that CS/DC/RST are not swapped, then lower `SPI_FREQUENCY` from 27 MHz to 20 MHz.

**Q2 `#include <Arduino.h>` is underlined in VS Code but `pio run` succeeds?**
IntelliSense is stale: run `PlatformIO: Rebuild IntelliSense Index` from the command palette, then `Developer: Reload Window` if it persists.

**Q3 `pio run` hangs while downloading the toolchain?**
Check the proxy port (7897 here) and export it in the same terminal; `pio run -v` shows the exact URL being fetched.

**Q4 The board is detected as N8 without PSRAM?**
PlatformIO's built-in board definition defaults to N8. This project ships `boards/esp32-s3-n16r8.json` (16 MB flash, `qio_opi` PSRAM), so `board = esp32-s3-n16r8` is the correct setting.

## Documentation Index

| Document | Description |
|---|---|
| `docs/protocol.md` | MQTT and REST contract |
| `docs/hardware.md` | Wiring tables and power budget |

---

© 2026 Wentao Liu · SWJTU–Leeds Joint School · Supervisor: Huiping Huang

## Device Configuration Page (no re-flashing)

Once the clock is on Wi-Fi it serves its own configuration page; open it from any phone or laptop on the same LAN:

```
http://192.168.31.173/          # the actual IP is printed on the serial console
http://alarm.local/             # mDNS name (some routers do not forward .local, the IP is safer)
```

The page offers two things:

| Action | Stored in | Takes effect |
|---|---|---|
| Pick a weather city (40 cities) | NVS `cfg/city` | Weather is fetched for the new coordinates immediately |
| Upload a background image (JPEG) | LittleFS `/bg.jpg` | Redrawn on upload, still there after reboot |

Constraints: JPEG only (there is no PNG decoder on the ESP32); 320×240 or a multiple of it works best.
The image is downscaled to fit and dimmed by 50% so the clock and labels stay readable.

Relevant source: `firmware/src/core/settings.cpp` (city table + NVS), `firmware/src/net/webcfg.cpp` (HTTP server and upload),
and `drawBgImg()` in `firmware/src/ui/ui.cpp` (TJpg_Decoder + dimming + push).

## Partition Table

`partitions.csv` splits the 16 MB flash into 3 MB for the app and 10 MB for LittleFS (label `spiffs`).
After changing the partition table, run `pio run -t erase` before flashing, otherwise the old filesystem data will not line up.

## Fonts

The Chinese glyphs on screen come from `include/ui_font_cn.h`, a bitmap font generated by `tools/gen_cnfont.py`
from STHeiti Medium (bundled with macOS) at 28/18/15 px. Microsoft YaHei was rejected: at 15 px its strokes are too thin
and break apart once binarised, whereas STHeiti Medium keeps an even stroke weight in a 1-bit bitmap.

## UI and Interaction (multi-page)

| Page | Entry | Content |
|------|-------|---------|
| Home | boot | Date / clock (12 or 24 h) / progress bar / weather card / alarm card / Home and Settings tiles |
| Weather detail | tap weather card | Temperature, condition, feels-like, humidity, 3-day high/low |
| Alarm list | tap alarm card | Up to 5 alarms: time + repeat + toggle; tap a row to edit, "Add alarm" at the bottom |
| Edit alarm | tap a row | Hour/minute steppers, repeat cycle, enable, delete, save |
| Smart home | tap Home tile | Two large cards: air conditioner (IR) and lamp (relay), tap to toggle |
| Settings | tap Settings tile | 12/24-hour clock, language (Chinese/English), last weather update time |

Interaction is implemented with touch coordinates via `ui::tap(x, y)`. Single serial characters simulate taps. Physical touch input still needs to be wired into the firmware:

| Key | Action |
|-----|--------|
| `w` / `a` / `c` | Home → weather detail / alarm list / smart home |
| `e` | Alarm list → edit first alarm |
| `s` | Home → settings |
| `t` / `l` | Toggle 12/24-hour clock or language on the settings page |
| `b` | Back to home |
| `q` | Dump the 320×100 screen region as hex to the serial console (debug) |

With an XPT2046 fitted, call `ui::tap(x, y)` from the touch callback; no page code needs to change.
