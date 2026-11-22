/**
 * @file  firmware_update.cpp
 * @brief See firmware_update.h. System module: WiFi-GitHub OTA, SD-card OTA,
 *        USB download mode. Ported from the former App12 (Firmware app) so the
 *        proven update logic is unchanged; only the app/Mooncake wrapper is gone.
 */
#include "firmware_update.h"
#include <Arduino.h>
#include <Update.h>
#include <SD_MMC.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include "esp_system.h"
#include "esp32-hal-tinyusb.h"     /* usb_persist_restart / restart_type_t */
#include "../bsp/devices.h"
#include "../bsp/config.h"          /* MEOWGOTCHI_FW_VERSION */
#include "../app/app_common/mk_tui.h"
#include "persist.h"
#include "app_sign.h"
#include "ota_rollback.h"

/* GitHub repo that hosts the releases. "latest" resolves to the newest
 * published release; the assets are then fetched by that exact tag, so the
 * image and its signature always come from the same release. (Builds before
 * v0.12 fetch .../releases/latest/download/firmware.bin — keep that asset name.) */
#define OTA_REPO      "FeralDevs/FeralCat"
#define OTA_LATEST    "https://github.com/" OTA_REPO "/releases/latest"
#define OTA_DOWNLOAD  "https://github.com/" OTA_REPO "/releases/download/"
#define OTA_UA        "MeowGotchi-OTA"

/* Mozilla root-CA bundle that ships precompiled in the Arduino core's mbedTLS
 * (IDF CONFIG_MBEDTLS_CERTIFICATE_BUNDLE_DEFAULT_FULL). Verifying the server
 * keeps a network attacker from serving an older, validly-signed release
 * (downgrade) or a fake "latest" tag; image integrity itself comes from the
 * signature. Cert dates are not checked (no MBEDTLS_HAVE_TIME_DATE), so this
 * works before the clock is synced. */
extern const uint8_t x509_crt_bundle_start[] asm("_binary_x509_crt_bundle_start");

static void fwu_tls(WiFiClientSecure& client)
{
    client.setCACertBundle(x509_crt_bundle_start);
}

/* SD paths. The detached Ed25519 signature sits next to the image. */
#define FW_PATH       "/firmware.bin"
#define FW_SIG_PATH   "/firmware.bin.sig"

#define FWU_ROWS 3

/* Active device for the current takeover (set in firmware_update_run). A single
 * updater runs at a time, so file-scope is safe and keeps the helpers tidy. */
static DEVICES* s_dev = nullptr;

/* Pending-request flag, set by the Settings button, drained by the launcher. */
static volatile bool s_pending = false;

/* ── Screens ─────────────────────────────────────────────────────────────── */

static void fwu_draw_menu(int sel)
{
    LGFX_Class& lcd = s_dev->Lcd;
    MK_TUI::clearScreen(lcd);
    MK_TUI::drawHeader(lcd, "Firmware");
    MK_TUI::drawMenuItem(lcd, 0, "Update over WiFi", "from GitHub",  sel == 0);
    MK_TUI::drawMenuItem(lcd, 1, "Update from SD",   "firmware.bin", sel == 1);
    MK_TUI::drawMenuItem(lcd, 2, "USB Download Mode", "flash via PC", sel == 2);
    MK_TUI::drawFooter(lcd, "Select", "Exit");
}

/* Blocking modal: show a message, wait for A/B, then return. */
static void fwu_modal(const char* line1, const char* line2, uint32_t color)
{
    LGFX_Class& lcd = s_dev->Lcd;
    MK_TUI::clearScreen(lcd);
    MK_TUI::drawHeader(lcd, "Firmware");
    lcd.setFont(&fonts::efontCN_16);
    lcd.setTextColor(color, (uint32_t)MK_PAL::BLACK);
    lcd.setCursor(MK_LAYOUT::PAD, 100);
    lcd.printf("%s", line1);
    if (line2 && line2[0]) {
        lcd.setTextColor((uint32_t)MK_PAL::TEXT_SEC, (uint32_t)MK_PAL::BLACK);
        lcd.setCursor(MK_LAYOUT::PAD, 122);
        lcd.printf("%s", line2);
    }
    MK_TUI::drawFooter(lcd, "OK", "");
    while (true) {
        s_dev->button.update();
        s_dev->button.tick();
        if (s_dev->button.A.pressed() || s_dev->button.B.pressed()) break;
        delay(20);
    }
}

/* One centred status line under the header — used for the connect/check steps. */
static void fwu_status(const char* line, uint32_t color)
{
    LGFX_Class& lcd = s_dev->Lcd;
    MK_TUI::clearScreen(lcd);
    MK_TUI::drawHeader(lcd, "WiFi Update");
    lcd.setFont(&fonts::efontCN_16);
    lcd.setTextColor(color, (uint32_t)MK_PAL::BLACK);
    lcd.setCursor(MK_LAYOUT::PAD, 110);
    lcd.printf("%s", line);
    MK_TUI::drawFooter(lcd, "", "Cancel");
}

/* Two-line Yes/No prompt. A = true, B = false. */
static bool fwu_confirm(const char* line1, const char* line2,
                        const char* btnA, const char* btnB,
                        const char* header = "WiFi Update")
{
    LGFX_Class& lcd = s_dev->Lcd;
    MK_TUI::clearScreen(lcd);
    MK_TUI::drawHeader(lcd, header);
    lcd.setFont(&fonts::efontCN_16);
    lcd.setTextColor((uint32_t)MK_PAL::TEXT_PRI, (uint32_t)MK_PAL::BLACK);
    lcd.setCursor(MK_LAYOUT::PAD, 96);
    lcd.printf("%s", line1);
    lcd.setTextColor((uint32_t)MK_PAL::ACCENT, (uint32_t)MK_PAL::BLACK);
    lcd.setCursor(MK_LAYOUT::PAD, 118);
    lcd.printf("%s", line2);
    MK_TUI::drawFooter(lcd, btnA, btnB);
    while (true) {
        s_dev->button.update();
        s_dev->button.tick();
        if (s_dev->button.A.pressed()) return true;
        if (s_dev->button.B.pressed()) return false;
        delay(20);
    }
}

/* ── USB download mode ───────────────────────────────────────────────────── */

static void fwu_usb_download()
{
    LGFX_Class& lcd = s_dev->Lcd;
    MK_TUI::clearScreen(lcd);
    MK_TUI::drawHeader(lcd, "Firmware");
    lcd.setFont(&fonts::efontCN_16);
    lcd.setTextColor((uint32_t)MK_PAL::ACCENT, (uint32_t)MK_PAL::BLACK);
    lcd.setCursor(MK_LAYOUT::PAD, 110);
    lcd.printf("Entering download mode...");
    delay(600);
    usb_persist_restart(RESTART_BOOTLOADER);   /* does not return */
    esp_restart();
}

/* ── SD-card OTA ─────────────────────────────────────────────────────────── */

static void fwu_sd_update()
{
    LGFX_Class& lcd = s_dev->Lcd;

    /* Robust SD probe (same approach as ui_sd_present): open "/", remount on
     * failure. The launcher mounts the global SD_MMC, so use that directly. */
    File root = SD_MMC.open("/");
    if (!root) {
        SD_MMC.end();
        if (!SD_MMC.begin("/sdcard", true, false, 10000) || !(root = SD_MMC.open("/"))) {
            fwu_modal("No SD card", "Insert a card and retry", MK_PAL::ERR);
            return;
        }
    }
    root.close();

    File f = SD_MMC.open(FW_PATH, FILE_READ);
    if (!f || f.isDirectory()) { if (f) f.close();
        fwu_modal("firmware.bin not found", "Copy it to the SD root", MK_PAL::ERR); return; }

    size_t sz = f.size();
    if (sz < 0x10000) { f.close(); fwu_modal("Image too small", "Not a valid firmware.bin", MK_PAL::ERR); return; }

    /* Release images carry a detached Ed25519 signature (release key, same as
     * apps). Phase 1 of the rollout: a present signature MUST verify; a missing
     * one only warns, so community/self-built images still flash. The check
     * runs over the very bytes written to flash, and the Updater withholds the
     * image header until Update.end(), so a rejected image never becomes
     * bootable — not even on power loss mid-write. */
    uint8_t sig[64];
    bool signed_img = false;
    File sf = SD_MMC.open(FW_SIG_PATH, FILE_READ);
    if (sf && !sf.isDirectory()) {
        bool sig_ok = sf.size() == sizeof(sig) && sf.read(sig, sizeof(sig)) == (int)sizeof(sig);
        sf.close();
        if (!sig_ok) { f.close(); fwu_modal("Bad signature file", "Expected 64-byte .sig", MK_PAL::ERR); return; }
        signed_img = true;
    } else {
        if (sf) sf.close();
        if (!fwu_confirm("Unsigned firmware", "Flash anyway?", "Flash", "Cancel", "SD Update")) {
            f.close(); return;
        }
    }

    /* Reaching the updater proves this image works; confirm it before the
     * other slot (our rollback target) is overwritten. */
    ota_rollback_confirm();
    if (!Update.begin(sz)) { f.close(); fwu_modal("Update init failed", Update.errorString(), MK_PAL::ERR); return; }

    meow_fw_verify_ctx vctx;
    if (signed_img) meow_fw_verify_begin(&vctx, sig);

    /* Static progress screen (only the bar/percent update each step). */
    MK_TUI::clearScreen(lcd);
    MK_TUI::drawHeader(lcd, "SD Update");
    lcd.setFont(&fonts::efontCN_16);
    lcd.setTextColor((uint32_t)MK_PAL::TEXT_PRI, (uint32_t)MK_PAL::BLACK);
    lcd.setCursor(MK_LAYOUT::PAD, MK_LAYOUT::CONTENT_Y + 16);
    lcd.printf("Writing firmware...");
    lcd.setTextColor((uint32_t)MK_PAL::ERR, (uint32_t)MK_PAL::BLACK);
    lcd.setCursor(MK_LAYOUT::PAD, MK_LAYOUT::CONTENT_Y + 38);
    lcd.printf("Do NOT power off.");
    lcd.setTextColor((uint32_t)(signed_img ? MK_PAL::OK : MK_PAL::TEXT_SEC), (uint32_t)MK_PAL::BLACK);
    lcd.setCursor(MK_LAYOUT::PAD, MK_LAYOUT::CONTENT_Y + 60);
    lcd.printf(signed_img ? "Signed release image" : "Unsigned image");

    static uint8_t buf[4096];
    size_t done = 0;
    int last = -1;
    while (f.available()) {
        int n = f.read(buf, sizeof(buf));
        if (n <= 0) break;
        if (signed_img) meow_fw_verify_update(&vctx, buf, n);
        if ((int)Update.write(buf, n) != n) {
            f.close(); Update.abort();
            if (signed_img) crypto_wipe(&vctx, sizeof(vctx));
            fwu_modal("Write error", Update.errorString(), MK_PAL::ERR);
            return;
        }
        done += n;
        int pct = (int)(done * 100 / sz);
        if (pct != last) {
            last = pct;
            MK_TUI::drawProgress(lcd, MK_LAYOUT::CONTENT_Y + 80, pct, nullptr);
            lcd.setFont(&fonts::efontCN_16);
            lcd.setTextColor((uint32_t)MK_PAL::ACCENT, (uint32_t)MK_PAL::BLACK);
            lcd.setCursor(MK_LAYOUT::W - 60, MK_LAYOUT::CONTENT_Y + 96);
            lcd.printf("%3d%%", pct);
        }
    }
    f.close();

    if (done != sz) {
        Update.abort();
        if (signed_img) crypto_wipe(&vctx, sizeof(vctx));
        fwu_modal("Read error", "firmware.bin incomplete", MK_PAL::ERR);
        return;
    }
    if (signed_img && !meow_fw_verify_final(&vctx)) {
        Update.abort();   /* header never written → the slot stays unbootable */
        fwu_modal("Bad signature - rejected", "Custom build? Delete .sig", MK_PAL::ERR);
        return;
    }

    if (Update.end(true)) {
        /* Auto-reboot into the freshly-written slot. Must NOT use fwu_modal here:
         * that blocks waiting for an A/B press, so the device looked stuck on
         * "Rebooting..." and never actually rebooted (Discord bug report). */
        MK_TUI::clearScreen(lcd);
        MK_TUI::drawHeader(lcd, "Firmware");
        lcd.setFont(&fonts::efontCN_16);
        lcd.setTextColor((uint32_t)MK_PAL::OK, (uint32_t)MK_PAL::BLACK);
        lcd.setCursor(MK_LAYOUT::PAD, 100);
        lcd.printf("Update complete");
        lcd.setTextColor((uint32_t)MK_PAL::ACCENT, (uint32_t)MK_PAL::BLACK);
        lcd.setCursor(MK_LAYOUT::PAD, 122);
        lcd.printf("Rebooting...");
        delay(800);
        esp_restart();
    } else {
        fwu_modal("Update failed", Update.errorString(), MK_PAL::ERR);
    }
}

/* ── WiFi-GitHub OTA ─────────────────────────────────────────────────────── */

/* Join the network saved in Settings. Blocks (with a Cancel) until connected,
 * timed out, or the user backs out. */
static bool fwu_wifi_connect()
{
    char ssid[33] = {};
    char pass[65] = {};
    persist_get_str(PKEY_WIFI_SSID, ssid, sizeof(ssid), "");
    persist_get_str(PKEY_WIFI_PASS, pass, sizeof(pass), "");
    if (ssid[0] == '\0') {
        fwu_modal("No saved WiFi", "Connect in Settings first", MK_PAL::ERR);
        return false;
    }

    if (s_dev->wifi.isConnected()) return true;

    fwu_status("Connecting WiFi...", MK_PAL::ACCENT);
    s_dev->wifi.begin();
    s_dev->wifi.connect(ssid, pass, 20000);

    while (true) {
        s_dev->wifi.update();
        if (s_dev->wifi.isConnected()) return true;

        WiFi_Class::State st = s_dev->wifi.getState();
        if (st == WiFi_Class::State::FAILED) {
            fwu_modal("WiFi failed", ssid, MK_PAL::ERR);
            return false;
        }
        s_dev->button.update();
        s_dev->button.tick();
        if (s_dev->button.B.pressed()) { s_dev->wifi.disconnect(); return false; }
        delay(50);
    }
}

/* Read the latest release tag from GitHub's redirect on /releases/latest. */
static bool fwu_fetch_latest_tag(char* out, size_t n)
{
    WiFiClientSecure client;
    fwu_tls(client);

    HTTPClient http;
    http.setUserAgent(OTA_UA);
    http.setConnectTimeout(10000);
    http.setTimeout(10000);
    if (!http.begin(client, OTA_LATEST)) return false;
    http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    const char* hdrs[] = { "Location" };
    http.collectHeaders(hdrs, 1);

    int code = http.GET();
    String loc = http.header("Location");
    http.end();

    /* 302 → .../releases/tag/<tag> ; 200 with no Location means no releases. */
    if (code != HTTP_CODE_FOUND && code != HTTP_CODE_MOVED_PERMANENTLY) return false;
    int slash = loc.lastIndexOf('/');
    if (slash < 0 || slash + 1 >= (int)loc.length()) return false;
    String tag = loc.substring(slash + 1);
    tag.trim();
    if (tag.isEmpty()) return false;
    strncpy(out, tag.c_str(), n - 1);
    out[n - 1] = '\0';
    return true;
}

/* Release tags go into a URL path — accept only the characters a tag uses. */
static bool fwu_tag_ok(const char* tag)
{
    if (!tag[0]) return false;
    for (const char* p = tag; *p; ++p)
        if (!isalnum((unsigned char)*p) && *p != '.' && *p != '-' && *p != '_') return false;
    return true;
}

enum FetchResult { FETCH_OK, FETCH_MISSING, FETCH_FAILED };

/* GET `url` into SD file `dest` (any previous copy is replaced). `progress`
 * draws the bar (for the big image; the 64-byte .sig is silent). Sizes outside
 * [min_sz, max_sz] are rejected. HTTP 404 → FETCH_MISSING; any other failure
 * shows its own error modal and returns FETCH_FAILED. */
static FetchResult fwu_fetch_to_sd(const char* url, const char* dest,
                                   int min_sz, int max_sz, const char* progress)
{
    WiFiClientSecure client;
    fwu_tls(client);

    HTTPClient http;
    http.setUserAgent(OTA_UA);
    http.setConnectTimeout(10000);
    http.setTimeout(15000);
    if (!http.begin(client, url)) { fwu_modal("Download failed", "Connect error", MK_PAL::ERR); return FETCH_FAILED; }
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);   /* → objects.githubusercontent.com */

    int code = http.GET();
    if (code == HTTP_CODE_NOT_FOUND) { http.end(); return FETCH_MISSING; }
    if (code != HTTP_CODE_OK) {
        http.end();
        char msg[24]; snprintf(msg, sizeof(msg), "HTTP %d", code);
        fwu_modal("Download failed", msg, MK_PAL::ERR);
        return FETCH_FAILED;
    }

    int total = http.getSize();          /* -1 if unknown */
    if (total >= 0 && (total < min_sz || total > max_sz)) {
        http.end(); fwu_modal("Bad download size", "Aborting", MK_PAL::ERR); return FETCH_FAILED;
    }

    SD_MMC.remove(dest);
    File f = SD_MMC.open(dest, FILE_WRITE);
    if (!f) { http.end(); fwu_modal("SD write failed", "Cannot open file", MK_PAL::ERR); return FETCH_FAILED; }

    LGFX_Class& lcd = s_dev->Lcd;
    if (progress) {
        MK_TUI::clearScreen(lcd);
        MK_TUI::drawHeader(lcd, "WiFi Update");
        lcd.setFont(&fonts::efontCN_16);
        lcd.setTextColor((uint32_t)MK_PAL::TEXT_PRI, (uint32_t)MK_PAL::BLACK);
        lcd.setCursor(MK_LAYOUT::PAD, MK_LAYOUT::CONTENT_Y + 16);
        lcd.printf("Downloading %s", progress);
    }

    WiFiClient* stream = http.getStreamPtr();
    static uint8_t buf[4096];
    int done = 0, last = -1;
    bool ok = true;
    uint32_t idle_since = millis();
    while (http.connected() && (total < 0 || done < total)) {
        size_t avail = stream->available();
        if (avail) {
            int n = stream->readBytes(buf, avail > sizeof(buf) ? sizeof(buf) : avail);
            if (n <= 0) break;
            if (done + n > max_sz || (int)f.write(buf, n) != n) { ok = false; break; }
            done += n;
            idle_since = millis();
            if (progress && total > 0) {
                int pct = (int)((int64_t)done * 100 / total);
                if (pct != last) {
                    last = pct;
                    MK_TUI::drawProgress(lcd, MK_LAYOUT::CONTENT_Y + 80, pct, nullptr);
                    lcd.setFont(&fonts::efontCN_16);
                    lcd.setTextColor((uint32_t)MK_PAL::ACCENT, (uint32_t)MK_PAL::BLACK);
                    lcd.setCursor(MK_LAYOUT::W - 60, MK_LAYOUT::CONTENT_Y + 96);
                    lcd.printf("%3d%%", pct);
                }
            }
        } else {
            if (millis() - idle_since > 15000) { ok = false; break; }   /* stalled */
            delay(10);
        }
    }
    f.close();
    http.end();

    if (!ok || (total > 0 && done < total) || done < min_sz) {
        SD_MMC.remove(dest);
        fwu_modal("Download incomplete", "Check WiFi and retry", MK_PAL::ERR);
        return FETCH_FAILED;
    }
    return FETCH_OK;
}

/* Download firmware.bin (+ firmware.bin.sig, if the release has one) of `tag`
 * to the SD card root. Both land under .part names and are only renamed into
 * place once complete, so the SD flasher never sees a half-file or an image
 * paired with a stale signature from an earlier download. */
static bool fwu_download_to_sd(const char* tag)
{
    /* Make sure the SD is mounted (launcher mounts the global SD_MMC). */
    File probe = SD_MMC.open("/");
    if (!probe) {
        SD_MMC.end();
        if (!SD_MMC.begin("/sdcard", true, false, 10000) || !(probe = SD_MMC.open("/"))) {
            fwu_modal("No SD card", "Insert a card and retry", MK_PAL::ERR);
            return false;
        }
    }
    probe.close();

    if (!fwu_tag_ok(tag)) { fwu_modal("Bad release tag", tag, MK_PAL::ERR); return false; }

    char url[160];
    snprintf(url, sizeof(url), OTA_DOWNLOAD "%s/firmware.bin.sig", tag);
    FetchResult sig = fwu_fetch_to_sd(url, FW_SIG_PATH ".part", 64, 64, nullptr);
    if (sig == FETCH_FAILED) return false;

    snprintf(url, sizeof(url), OTA_DOWNLOAD "%s/firmware.bin", tag);
    FetchResult img = fwu_fetch_to_sd(url, FW_PATH ".part", 0x10000, 0x800000, tag);
    if (img != FETCH_OK) {
        SD_MMC.remove(FW_SIG_PATH ".part");
        if (img == FETCH_MISSING) fwu_modal("Download failed", "HTTP 404", MK_PAL::ERR);
        return false;
    }

    SD_MMC.remove(FW_PATH);
    SD_MMC.remove(FW_SIG_PATH);
    if (!SD_MMC.rename(FW_PATH ".part", FW_PATH) ||
        (sig == FETCH_OK && !SD_MMC.rename(FW_SIG_PATH ".part", FW_SIG_PATH))) {
        SD_MMC.remove(FW_PATH ".part");
        SD_MMC.remove(FW_PATH);
        SD_MMC.remove(FW_SIG_PATH ".part");
        fwu_modal("SD write failed", "Rename error", MK_PAL::ERR);
        return false;
    }
    return true;
}

static void fwu_wifi_update()
{
    if (!fwu_wifi_connect()) return;

    fwu_status("Checking GitHub...", MK_PAL::ACCENT);
    char tag[24] = {};
    if (!fwu_fetch_latest_tag(tag, sizeof(tag))) {
        fwu_modal("Update check failed", "No release found", MK_PAL::ERR);
        s_dev->wifi.disconnect();
        return;
    }

    /* Same tag as this build → nothing to do. */
    if (strcmp(tag, MEOWGOTCHI_FW_VERSION) == 0) {
        fwu_modal("Up to date", tag, MK_PAL::OK);
        s_dev->wifi.disconnect();
        return;
    }

    /* Offer the download. */
    char verline[48];
    snprintf(verline, sizeof(verline), "%s  ->  %s", MEOWGOTCHI_FW_VERSION, tag);
    if (!fwu_confirm("New version available", verline, "Download", "Cancel")) {
        s_dev->wifi.disconnect();
        return;
    }

    bool got = fwu_download_to_sd(tag);
    s_dev->wifi.disconnect();
    if (!got) return;

    /* Downloaded to SD. Offer to flash it now via the SD-OTA path. */
    char doneline[32];
    snprintf(doneline, sizeof(doneline), "Downloaded %s", tag);
    if (fwu_confirm(doneline, "Flash it now?", "Update", "Later"))
        fwu_sd_update();   /* reboots on success */
}

/* ── Public API ──────────────────────────────────────────────────────────── */

extern "C" void firmware_update_request(void) { s_pending = true; }

extern "C" int firmware_update_take_pending(void)
{
    if (!s_pending) return 0;
    s_pending = false;
    return 1;
}

void firmware_update_run(DEVICES* dev)
{
    if (!dev) return;
    s_dev = dev;

    int  sel   = 0;
    bool dirty = true;
    while (true) {
        dev->button.update();
        dev->button.tick();

        /* B (short or long) exits back to the caller. */
        if (dev->button.B.pressed() || dev->button.B.isLongPress()) break;

        if (dev->button.Up.pressed())   { sel = (sel + FWU_ROWS - 1) % FWU_ROWS; dirty = true; }
        if (dev->button.Down.pressed()) { sel = (sel + 1) % FWU_ROWS;            dirty = true; }
        if (dev->button.A.pressed()) {
            switch (sel) {
                case 0:  fwu_wifi_update();  break;
                case 1:  fwu_sd_update();    break;
                default: fwu_usb_download(); break;
            }
            dirty = true;   /* redraw the menu after a sub-flow returns */
        }

        if (dirty) { fwu_draw_menu(sel); dirty = false; }
        delay(20);
    }

    s_dev = nullptr;
}
