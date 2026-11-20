/**
 * @file  app_store.h
 * @brief App Store — a SYSTEM MODULE (not an app).
 *
 * Fetches a curated catalog of signed native ELF apps over WiFi and installs
 * them to /apps, verifying each app's Ed25519 signature on-device before it is
 * kept. Reached from Settings ▸ System ▸ App Store: the settings button calls
 * app_store_request(); the launcher notices the pending request in its GUI loop
 * and runs the blocking full-screen takeover (same model as firmware_update).
 *
 * Trust model: single-key, curated. catalog.json is signed with the FeralCat
 * release key (catalog.json.sig) and verified against APP_SIGN_PUBKEY before it
 * is parsed; it pins the size and SHA-256 of each app.elf and manifest.ini, so
 * the manifest is covered too. Every app.elf additionally carries its own
 * release-key signature (checked here and again by elf_runner at launch). A
 * monotonically increasing catalog "seq" stops replay of an older catalog.
 *
 * Installs are atomic: files are staged under /.appstore/new/<id>, checked,
 * then swapped into /apps/<id> by directory rename, so a failed or interrupted
 * install never leaves a working app deleted (see app_store_recover).
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Settings UI → request the App Store. Cheap; just sets a flag. */
void app_store_request(void);

/* Launcher → returns 1 (and clears the flag) if the store was requested. */
int app_store_take_pending(void);

/* Finish or roll back an App Store install interrupted by power loss. Cheap
 * when there is nothing to do; call before scanning /apps. */
void app_store_recover(void);

#ifdef __cplusplus
}

class DEVICES;
/* Launcher → run the blocking App Store takeover (browse + install), then
 * return. Renders via LovyanGFX and reads the buttons directly, so LVGL should
 * be paused around the call (same as running a full-screen app). */
void app_store_run(DEVICES* dev);
#endif
