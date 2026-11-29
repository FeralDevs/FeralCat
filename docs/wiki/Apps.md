# Apps

Open the apps grid from the home screen (joystick **Left**) — a scrollable
3-column grid. Universal controls: **A** = primary action, **short B** =
secondary/toggle, **hold B** = exit. **Hold A+B** (~0.7 s) for an
[[On-Device Screenshots|on-device screenshot]] — works on the system screens and
in most apps.

**Origin:** 🐱 = custom (built for this fork) · 📦 = from the original firmware.

## Security / WiFi & BLE

| App | Origin | One-liner |
|---|:--:|---|
| [[MeowGotchi]] | 🐱 | Pwnagotchi-style WiFi hunter — sniff, handshake capture, opt-in deauth |
| [[WiFi Analyzer]] | 🐱 | Scan 2.4 GHz → per-AP detail (BSSID, signal, security) |
| [[Deauth Detector]] | 🐱 | Deauth/disassoc monitor + Attacker Log (MAC + RSSI) |
| [[Probe Sniffer]] | 🐱 | Nearby devices + the SSIDs they leak |
| [[Rogue Radar]] | 🐱 | Evil-Twin scan + Beacon-Flood / Karma monitor |
| [[Tracker Detector]] | 🐱 | AirTag / Tile / SmartTag anti-stalking |
| [[BLE Spam Detector]] | 🐱 | Apple/Google/MS/Samsung BLE popup floods |
| [[BLE Spam]] | 📦 | Send BLE advertisement bursts (educational) |
| [[Bad USB]] | 📦 | USB-HID keystroke injection (Ducky-style) |
| [[Infrared]] | 📦 | IR record/replay + universal remote |

## Tools

| App | Origin | One-liner |
|---|:--:|---|
| [[Firmware Updates\|Firmware]] | 🐱 | Update over WiFi / from SD / USB download mode |
| [[Script Runner]] | 🐱 | Run Berry `.be` scripts from the SD card |

## Desktop gadgets

| App | Origin | One-liner |
|---|:--:|---|
| [[PC Monitor]] | 📦 | PC CPU/GPU/temps over USB serial (°C fix) |
| [[Air Mouse]] | 📦 | Move the host cursor with the IMU (BT HID) |
| [[VU Meter]] | 📦 | Mic audio-level meter |
| [[Retro TV]] | 📦 | Retro TV animation |
| [[Matrix Rain]] | 📦 | Digital-rain screensaver |
| [[Dino]] | 📦 | Offline dino jump game |

*(Stock apps not carried over: Music Player, Webserial, LED Matrix, AI Chat.)*

## Native SD apps

Native apps live on the SD card as `/apps/<dir>/` with a signed `app.elf`, its
`app.elf.sig` and a `manifest.ini`. They appear as tiles the first time the
apps grid is opened.

- **`api=`** in `manifest.ini` is the app ABI version the app was built
  against (missing = `1`). The firmware refuses an app whose `api=` is higher
  than it supports (`MK_APP_API_VERSION` in `src/system/mk_app_abi.h`) with the
  toast *"App needs newer firmware"* — update the firmware, then retry. A
  malformed value is refused too. `nes_api=` (NES frontend) must match exactly.
- **Cleanup on exit:** when an app returns, the firmware stops every WiFi/BLE
  monitor or media player it started (even paused ones), hands the speaker back
  to system sounds and frees the app's screen canvas, so one app can't leave the
  radio or audio busy for the next.
- **Crash report:** if an app takes the device down (hard fault, watchdog, or a
  power-key hold out of a hung app), the next boot shows *"<app> crashed last
  time"* (*"did not exit"* after a power cut) and appends one line to
  **`/logs/crash.log`** on the SD card: time (if the clock is set), firmware
  version, app directory, stage (`load` = while loading, `run` = inside the
  app) and the ESP reset reason. Include that line when reporting a bug.

## Custom system features (all 🐱)

[[Firmware Updates]] · [[SD Settings Backup]] · [[WiFi Time Sync]] ·
[[On-Device Screenshots]] · [[Settings Rail]] · [[Boot Splash]] · [[Script Runner]]
— plus the **boot fixes** that make the open-source firmware run at all (see
[[Hardware and Gotchas]]).
