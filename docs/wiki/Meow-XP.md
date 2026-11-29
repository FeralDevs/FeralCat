# Meow XP (leveling)

> 🐱 **Custom** — built for this fork (not in the original firmware).

A device-wide experience/leveling system. The whole point is to reward *using*
the MeowKit — XP trickles in just from carrying it and poking around, and "finds"
(WiFi handshakes, and more later) give a bonus on top. Your level shows on the
**Home screen**, and a banner pops when you level up.

## Where you see it

- **Home screen** — a thin XP progress bar along the bottom, next to the
  navigation cross, with a **"Lv N"** badge at its right end. It fills toward the
  next level and resets up a level when you get there.
- **Level-up banner** — a green **"Level N — Title!"** toast slides in over
  whatever you're doing when you cross a level.

## How you earn XP

Everything nudges the bar; finds spike it.

| Action | XP |
|---|---|
| Screen on / actively using it | **+1 per minute** |
| On but screen off (in your pocket) | **+1 per 5 minutes** |
| Open an app (built-in, native SD app or Lua app) | **+2** (rate-limited to once / 2 min) |
| **First-ever** open of an app | **+20** (explore the whole toolset once) |
| Run a Berry script (Script Runner) | **+5** per successful run |
| **WiFi handshake captured** (MeowGotchi) | **+15** |

> Passive WiFi scan counts (APs/clients seen) deliberately award **nothing** —
> in a busy area that would flood the bar and defeat the "fidget with it" goal.
> More find bonuses (rogue AP / tracker / BLE-spam / deauth detectors, +3 each)
> are planned for a later release.

## Levels & titles

XP needed to *reach* level L is `25·(L-1)·L` → 0, 50, 150, 300, 500, 750, 1050…
so early levels come quickly and later ones take real playtime.

| Level | Title |
|---|---|
| 1 | Kitten |
| 2 | Script Kitty |
| 3 | Packet Prowler |
| 4 | Handshake Hunter |
| 5 | WiFi Wizard |
| 6–7 | Deauth Diva |
| 8+ | Legendary Meow |

## Where it's saved

Your progress **survives reboots and reflashes**, like the rest of the SD-backed
state:

- The live counters sit in RAM; every earn is written to **NVS** (internal flash)
  immediately, so a crash or sudden power-off loses nothing.
- Roughly **once a minute** (and on shutdown) the state is flushed to
  **`/system/xp.txt`** on the SD card — the durable, portable copy. Move the card
  to another MeowKit and your level comes with it.
- **On boot the SD copy wins.** After a reflash wipes NVS, your level is restored
  from the card. With no card, XP still earns into NVS and syncs once a card is in.
  (The list of opened SD apps is merged instead — it only ever grows.)

The file is plain `key=value` lines: `xp`, `hs`, `play`, `apps`, `sum`, then one
`app=<hash>` line per opened SD app and an `appsum` guarding those. Older firmware
ignores the `app`/`appsum` lines, so a card works in both directions (an older
build just drops the SD-app list when it next rewrites the file).

### Which apps count as "already opened"

The first-open bonus is remembered per app, by a **stable key** — never by the
app's position in the Apps menu, so reordering the menu or installing more apps
never mixes up your history:

- **Built-in apps** each own a fixed bit in a 32-bit mask (`apps=` in
  `xp.txt`), assigned in the `APP_BUILTINS` table in `src/app/app.h`:

  | Bit | App | Bit | App |
  |---|---|---|---|
  | 0 | Dino | 6 | BLE Spam |
  | 1 | Matrix Rain | 7 | Bad USB |
  | 2 | VU Meter | 8 | Infrared |
  | 3 | Retro TV | 9 | MeowGotchi |
  | 4 | PC Monitor | 10 | Script Runner |
  | 5 | Air Mouse | 11 | Lua App manager (opt-in) |

  **Rule for developers: never reuse or renumber a bit.** A new built-in app
  takes the next free bit (12, 13, …); a removed app's bit stays retired.
- **SD apps** — native apps (`elf:<dir>`) and Lua apps (`lua:<id>`), including
  everything from the App Store — are remembered as a short hash of that key.
  Up to **64** SD apps are tracked; beyond that, new apps still earn the +2 open
  XP but no first-open bonus. A native app only earns XP once it actually ran
  (not when it was blocked, e.g. unsigned).

### Tamper check

`/system/xp.txt` carries a checksum, so hand-editing the file to inflate your
level makes it fail validation — it's ignored on load (your NVS value is kept) and
the serial log prints `[xp] backup checksum mismatch — ignored`. The checksum is
device-independent so the card stays portable; since the firmware is open-source
this only deters casual editing, by design.

## Backup / restore

**Settings ▸ Backup** has **Backup XP** (write the SD copy now) and **Restore XP**
(load level & lifetime stats from the card — applied live, no reboot). XP already
auto-syncs and auto-restores, so these are just manual parity with the WiFi /
settings backup entries. See **[[SD Settings Backup]]**.

## Under the hood

`src/system/meow_xp.{h,cpp}` — a small C module any code can call: `meow_xp_tick()`
(the time trickle, driven each frame by the launcher), `meow_xp_add()` /
`meow_xp_add_handshake()` / `meow_xp_app_open(xp_bit)` (built-ins) /
`meow_xp_app_open_key(key)` (SD apps) for the earners, and
`meow_xp_level()/pct()/title()` for the Home bar. State persists via
[`persist`](https://github.com/FeralDevs/FeralCat/tree/main/src/system/persist.h)
(NVS keys `xp`, `xp_hs`, `xp_play`, `xp_apps`, `xp_seen`) and `/system/xp.txt` (SD).
