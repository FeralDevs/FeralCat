# Firmware Updates

<img src="screenshots/firmware-menu.png" width="320" alt="Firmware-Updates screenshot">

> 🐱 **Custom** — built for this fork (not in the original firmware).

Once you're on this firmware you never need a computer to update again — the
device can pull a new build over WiFi or flash one from the SD card. Both use a
**dual-OTA** flash layout so a failed/interrupted write rolls back to the current
firmware instead of bricking.

Open the **Firmware** app (or **Settings ▸ System ▸ Firmware ▸ Open**). It offers
three options:

## Update over WiFi (from GitHub)

**Firmware → Update over WiFi → A.** It reconnects to the WiFi saved in
**Settings ▸ WiFi**, reads this repo's latest release tag via GitHub's
`releases/latest` redirect (no API token, no rate limit), and if it differs from
the running build, downloads `firmware.bin` and its signature `firmware.bin.sig`
from that exact release to the SD card and offers to flash it.

- The download lands in `firmware.bin.part` / `firmware.bin.sig.part` and is only
  promoted after a complete, size-checked transfer — a dropped download never
  leaves a half-file (or an image paired with an old signature) for the flasher.
- HTTPS is verified against the built-in root-CA bundle, so nobody on the network
  can feed the device a fake "latest" tag or an older release; the image itself
  is checked by its signature (see *Signed updates*).
- A device must already be running a build that *has* this feature, so the first
  hop is a manual SD/USB flash; after that it self-updates.

## Update from SD

Copy **`firmware.bin`** and **`firmware.bin.sig`** to the SD-card root, then
**Firmware → Update from SD → A**. It streams the image into the *spare* OTA
slot, checks the signature, sets it as the boot partition, and reboots. Use
`firmware.bin` (the app image) — **not** the `…-merged-0x0.bin`.

## Signed updates

Release images are signed with the FeralCat release key (Ed25519, the same key
that signs the apps). Each release ships `firmware.bin.sig` next to
`firmware.bin`; the device checks it **while** it writes the image, before the
new slot is made bootable:

| `firmware.bin.sig` | Result |
|---|---|
| present and valid | flashes (*"Signed release image"*) |
| missing | warning *"Unsigned firmware — Flash anyway?"* (**B** cancels) |
| present but wrong | **rejected**, nothing is flashed |

A rejected image never becomes bootable — the device keeps running the current
firmware. If you flash **your own build** from SD and get *"Bad signature"*,
delete the leftover `firmware.bin.sig` from the card (an unsigned image only
warns). *(A later release will refuse unsigned images unless
Settings ▸ Features ▸ Allow unsigned firmware is on.)*

The first update **to** v0.12 from an older build can't be checked yet (the old
firmware doesn't know about signatures). To be strict about that one hop, do it
through the [web installer](https://feraldevs.github.io/FeralCat-Installer/).

## Automatic rollback

After an OTA/SD update the new firmware has to boot to its main screen and run
for a few seconds before it is accepted. If it crashes or hangs during boot and
you reset it, the bootloader switches back to the previous firmware by itself.

## USB Download Mode

**Firmware → USB Download Mode → A** reboots into the ROM serial bootloader
(`usb_persist_restart(RESTART_BOOTLOADER)`) — no BOOT button needed — so you can
flash from a computer. See **[[Flashing and Recovery]]**.

## Flash layout (dual-OTA)

```
nvs       0x009000  20 KB
otadata   0x00e000   8 KB   ← records which slot to boot
app0      0x010000  7.94 MB ← runs from here
app1      0x800000  7.94 MB ← an update is written here, then booted
coredump  0xFF0000  64 KB
```

The two app slots are why the app has ~7.94 MB (not 16 MB) to live in — the spare
copy is what makes self-update safe. A **one-time USB flash** of
`feralcat-OTA-merged-0x0.bin` at `0x0` installs this layout when coming from
stock.
