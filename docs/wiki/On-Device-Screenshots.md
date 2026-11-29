# On-Device Screenshots

> 🐱 **Custom** — built for this fork (not in the original firmware).

Capture what's on screen to the SD card — no computer.

## Use it
Press **A and B together and hold them for about 0.7 s**. The current screen is
saved to **`/screenshots/shot_NNNN.bmp`** on the SD (24-bit BMP).

- **Confirmation:** on the home screen, menus and settings a green
  *"Screenshot: shot_NNNN.bmp"* banner appears; inside an app the screen edge
  flashes white. With **Key Tone** on you also hear a click.
- One shot per hold — release both buttons before taking the next.
- The hold is **never** read as "hold B = exit", so you can screenshot an app
  without leaving it. Press both at (nearly) the same moment: within ~80 ms of
  each other neither press acts as a normal A/B tap. On the system screens, native
  apps, MeowGotchi and Script Runner a single A or B tap therefore reaches the
  screen ~80 ms later than before; other built-in apps see the first button of a
  slow pair as a normal tap.
- No card, or the card is shared over **USB storage**: you get a
  *"Screenshot: no SD card"* notice and nothing is written.

## What can be captured
| Screen | Captured? |
|---|---|
| Home, Apps grid, Settings, Clock, SD browser, WiFi, pickers (LVGL screens) | ✅ |
| Native SD apps — WiFi Analyzer, Deauth / BLE-Spam / Tracker detectors, Rogue Radar, Probe Sniffer, MeowPlayer, NES ROM picker | ✅ |
| MeowGotchi, Script Runner | ✅ |
| Dino | ✅ (its 128×128 game buffer, unscaled) |
| PC Monitor, Lua apps (LVGL) | ✅ |
| Matrix Rain, VU Meter, Retro TV, Air Mouse, BLE Spam, Bad USB, Infrared | ❌ — shows *"Screenshot not available here"* |
| NES gameplay | ❌ — A+B is a game input there, the chord is off |

The ❌ apps draw straight to the panel with no off-screen copy. The notice is
drawn over the app and stays until the app next repaints that part of the screen.

## How it works
The ST7789 panel has **no read (MISO) line**, so the framebuffer can't be read
back — a screenshot has to come from an off-screen copy of what's on screen:

1. **Native SD apps** draw through the app SDK into an off-screen canvas sprite
   (`mk_gfx_present` pushes it), so the canvas *is* the screen. The SDK checks the
   chord in `mk_input_poll()`.
2. **Built-in apps with a full-frame sprite** (MeowGotchi, Script Runner, Dino)
   register it with `screenshot_set_source()` while they're open.
3. **LVGL screens** are re-rendered off screen with LVGL's `lv_snapshot` into a
   ~150 KB PSRAM buffer, saved, and freed (toasts on the top layer aren't in the
   shot).

The chord is checked centrally — the launcher loop (home/menus and built-in apps)
and the app SDK's input poll (native apps) — see `src/system/screenshot.h`.

### Why A+B?
The old chord (joystick Up+Down) is physically impossible on a single stick
([issue #22](https://github.com/FeralDevs/FeralCat/issues/22)). A and B are both
face buttons — one thumb across both, or two hands. The **power button** is out
(a single press = sleep, a long hold = hardware power-off) and the joystick centre
isn't wired. The 0.7 s hold keeps an accidental brush of both from firing, and is
shorter than the 1 s "hold B = exit", which the chord cancels anyway until the
buttons are released.

## Tip
The LVGL system screens can also be rendered on a computer in the desktop
simulator (see [[Building from Source]]) — handy for documentation images.
