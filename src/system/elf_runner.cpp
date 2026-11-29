/**
 * @file elf_runner.cpp
 * @brief See elf_runner.h. Spike wrapper around lib/elf_loader.
 */
#include "elf_runner.h"
#include <Arduino.h>
#include <SD_MMC.h>
#include <cstring>
#include <cstdlib>
#include "esp_elf.h"
#include "persist.h"
#include "app_sign.h"
#include "mk_nes_abi.h"
#include "app_sdk.h"
#include "../bsp/config.h"           /* MEOWGOTCHI_FW_VERSION */
#include <esp_system.h>              /* esp_reset_reason */
#include <time.h>

/* Crash breadcrumb: "<stage>:<dir>" in NVS while an app is loading/running,
 * erased once it returns. Survives a hard fault, so the next boot can tell
 * which app took the device down (meow_elf_crash_check). Three NVS writes per
 * launch at most: "load" before relocation, "run" before the entry, erase. */
static void elf_breadcrumb(const char* stage, const char* dir)
{
    char v[48];
    snprintf(v, sizeof(v), "%s:%s", stage, dir);
    persist_set_str(PKEY_ELF_CRUMB, v);
}

void meow_elf_breadcrumb_clear(void)
{
    char v[4];
    persist_get_str(PKEY_ELF_CRUMB, v, sizeof(v), "");
    if (v[0]) persist_erase_key(PKEY_ELF_CRUMB);   /* read first: no write/log when unset */
}

/* "/apps/<dir>/app.elf" → "<dir>"; any other path → its file name. */
static void app_dir_of(const char* path, char* out, size_t n)
{
    const char* end  = strrchr(path, '/');
    const char* from = path;
    if (end && end > path) {
        const char* p = end - 1;
        while (p > path && *p != '/') p--;
        from = (*p == '/') ? p + 1 : p;
    } else {
        end = path + strlen(path);
        if (*from == '/') from++;
    }
    size_t L = (size_t)(end - from);
    if (L == 0) { from = path; L = strlen(path); }
    if (L > n - 1) L = n - 1;
    memcpy(out, from, L);
    out[L] = '\0';
}

static const char* reset_reason_str(esp_reset_reason_t r)
{
    switch (r) {
        case ESP_RST_POWERON:   return "POWERON";
        case ESP_RST_EXT:       return "EXT";
        case ESP_RST_SW:        return "SW";
        case ESP_RST_PANIC:     return "PANIC";
        case ESP_RST_INT_WDT:   return "INT_WDT";
        case ESP_RST_TASK_WDT:  return "TASK_WDT";
        case ESP_RST_WDT:       return "WDT";
        case ESP_RST_DEEPSLEEP: return "DEEPSLEEP";
        case ESP_RST_BROWNOUT:  return "BROWNOUT";
        case ESP_RST_SDIO:      return "SDIO";
        default:                return "UNKNOWN";
    }
}

int meow_elf_crash_check(char* app, size_t app_len, int* power_loss, int sd_ok)
{
    char v[48];
    persist_get_str(PKEY_ELF_CRUMB, v, sizeof(v), "");
    /* Legacy int breadcrumb from older firmware: drop it once (read first —
     * erasing a missing key logs an NVS error). */
    if (persist_get_int(PKEY_ELF_STAGE, -1) != -1) persist_erase_key(PKEY_ELF_STAGE);
    if (!v[0]) return 0;

    char* colon       = strchr(v, ':');
    const char* dir   = colon ? colon + 1 : v;
    const char* stage = colon ? v : "?";
    if (colon) *colon = '\0';

    const esp_reset_reason_t rr = esp_reset_reason();
    Serial.printf("[elf] unfinished run: app=%s stage=%s reset=%s\n",
                  dir, stage, reset_reason_str(rr));

    if (sd_ok) {
        char ts[24] = "time-unset";
        time_t now = time(nullptr);
        if (now > 1700000000) {              /* RTC/NTP has set the clock */
            struct tm tmv;
            localtime_r(&now, &tmv);
            strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tmv);
        }
        if (!SD_MMC.exists("/logs")) SD_MMC.mkdir("/logs");
        File f = SD_MMC.open("/logs/crash.log", FILE_APPEND);
        if (f) {
            f.printf("%s fw=%s app=%s stage=%s reset=%s(%d)\n",
                     ts, MEOWGOTCHI_FW_VERSION, dir, stage,
                     reset_reason_str(rr), (int)rr);
            f.close();
        }
    }

    if (app && app_len) {
        strncpy(app, dir, app_len - 1);
        app[app_len - 1] = '\0';
    }
    /* Power-on/external reset = power was cut (e.g. a 4 s power-key hold out of
     * a hung app), not a firmware fault. */
    if (power_loss) *power_loss = (rr == ESP_RST_POWERON || rr == ESP_RST_EXT) ? 1 : 0;
    persist_erase_key(PKEY_ELF_CRUMB);
    return 1;
}

int meow_elf_run_file(const char* path, int argc, char* argv[],
                      char* msg, size_t msg_len)
{
    auto say = [&](const char* s) { if (msg && msg_len) { strncpy(msg, s, msg_len - 1); msg[msg_len - 1] = '\0'; } };

    File f = SD_MMC.open(path, FILE_READ);
    if (!f) { say("open failed"); Serial.printf("[elf] open %s failed\n", path); return -1; }
    size_t sz = f.size();
    if (sz == 0 || sz > 512 * 1024) { f.close(); say("bad size"); return -2; }

    /* ELF image buffer: PSRAM is fine for the *file bytes* (the loader copies
     * executable segments into exec-capable RAM itself). */
    uint8_t* buf = (uint8_t*)heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) buf = (uint8_t*)malloc(sz);
    if (!buf) { f.close(); say("out of memory"); return -3; }
    size_t rd = f.read(buf, sz);
    f.close();
    if (rd != sz) { free(buf); say("read short"); return -4; }

    /* Signature gate: apps carry a detached 64-byte Ed25519 sig at "<path>.sig".
     * A valid signature always runs; an unsigned or tampered app runs only when
     * the user has enabled "Allow unsigned apps" in Settings ▸ Features. */
    bool sig_ok = false;
    {
        char sigpath[128];
        snprintf(sigpath, sizeof(sigpath), "%s.sig", path);
        File sf = SD_MMC.open(sigpath, FILE_READ);
        if (sf) {
            uint8_t sig[64];
            if (sf.size() == 64 && sf.read(sig, 64) == 64)
                sig_ok = meow_app_verify(buf, sz, sig, sizeof(sig));
            sf.close();
        }
    }
    if (!sig_ok) {
        if (persist_get_int(PKEY_ELF_UNSIGNED, 0) == 0) {
            free(buf);
            say("unsigned - enable in Settings");
            Serial.printf("[elf] %s blocked: no valid signature\n", path);
            return -7;
        }
        Serial.printf("[elf] WARNING: running unsigned app %s\n", path);
    }

    Serial.printf("[elf] %s: %u bytes, %s, loading...\n",
                  path, (unsigned)sz, sig_ok ? "signed" : "UNSIGNED");

    /* Breadcrumb from here: open/read/verify fail cleanly, relocation and the
     * app itself are what can fault the device. */
    char dir[32];
    app_dir_of(path, dir, sizeof(dir));
    elf_breadcrumb("load", dir);

    esp_elf_t elf;
    int r = esp_elf_init(&elf);
    if (r != 0) { free(buf); meow_elf_breadcrumb_clear(); say("init failed");
                  Serial.printf("[elf] init=%d\n", r); return -5; }

    r = esp_elf_relocate(&elf, buf);
    if (r != 0) { esp_elf_deinit(&elf); free(buf); meow_elf_breadcrumb_clear();
                  say("relocate failed"); Serial.printf("[elf] relocate=%d\n", r); return -6; }

    Serial.println("[elf] running app_main...");
    elf_breadcrumb("run", dir);
    /* esp_elf_request() discards the entry's return value (always returns 0),
     * so call the relocated entry directly to surface app_main's real result. */
    int rc = elf.entry ? elf.entry(argc, argv) : -100;
    // Service workers and peripheral ownership must end before app code unloads.
    mk_nes_end();
    app_sdk_session_end();   // monitors, codec hand-back, canvas — after NES
    Serial.printf("[elf] app returned %d\n", rc);

    esp_elf_deinit(&elf);
    free(buf);
    meow_elf_breadcrumb_clear();   /* clean exit: nothing to report next boot */

    char b[48];
    snprintf(b, sizeof(b), "ran ok, returned %d", rc);
    say(b);
    return rc;
}
