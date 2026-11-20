/**
 * @file  app_store.cpp
 * @brief App Store system module — see app_store.h.
 *
 * Flow: connect saved WiFi → GET catalog.json + catalog.json.sig → verify the
 * catalog with the release key → reject a catalog older than the newest one
 * seen (seq) → parse + validate → browse list → on select, download app.elf,
 * app.elf.sig and manifest.ini into a staging dir, checking each file's size
 * and SHA-256 against the signed catalog → verify the ELF signature → swap the
 * staging dir into /apps/<id> → rescan the launcher catalog.
 * Modeled on firmware_update (blocking LovyanGFX takeover, direct button reads).
 */
#include "app_store.h"
#include <Arduino.h>
#include <SD_MMC.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <esp_heap_caps.h>
#include <mbedtls/sha256.h>
#include "../bsp/devices.h"
#include "../bsp/config.h"
#include "../app/app_common/mk_tui.h"
#include "persist.h"
#include "app_sign.h"
#include "app_store_catalog.h"
#include "native_apps.h"

/* Curated catalog hosted on the FeralCat Installer Pages site (same origin as
 * the app files it references). */
static const char* AS_CATALOG     = "https://feraldevs.github.io/FeralCat-Installer/apps/catalog.json";
static const char* AS_CATALOG_SIG = "https://feraldevs.github.io/FeralCat-Installer/apps/catalog.json.sig";
static const char* AS_BASE        = "https://feraldevs.github.io/FeralCat-Installer/";

/* Install staging, outside /apps so neither launcher scan ever sees it:
 *   /.appstore/new/<id>  downloads being verified
 *   /.appstore/old/<id>  previous install while the new one is swapped in */
static const char* AS_STAGE_ROOT = "/.appstore";
static const char* AS_NEW_ROOT   = "/.appstore/new";
static const char* AS_OLD_ROOT   = "/.appstore/old";

static DEVICES*      s_dev     = nullptr;
static volatile bool s_pending = false;

extern "C" void app_store_request(void)      { s_pending = true; }
extern "C" int  app_store_take_pending(void) { int p = s_pending; s_pending = false; return p; }

static StoreApp s_apps[AS_MAX_APPS];
static int      s_napps = 0;

/* ── UI helpers (mirrors firmware_update) ───────────────────────────────── */
static void as_status(const char* line, uint32_t color)
{
    LGFX_Class& lcd = s_dev->Lcd;
    MK_TUI::clearScreen(lcd);
    MK_TUI::drawHeader(lcd, "App Store");
    lcd.setFont(&fonts::efontCN_16);
    lcd.setTextColor(color, (uint32_t)MK_PAL::BLACK);
    lcd.setCursor(MK_LAYOUT::PAD, 110);
    lcd.printf("%s", line);
    MK_TUI::drawFooter(lcd, "", "Cancel");
}

static void as_modal(const char* line1, const char* line2, uint32_t color)
{
    LGFX_Class& lcd = s_dev->Lcd;
    MK_TUI::clearScreen(lcd);
    MK_TUI::drawHeader(lcd, "App Store");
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
        s_dev->button.update(); s_dev->button.tick();
        if (s_dev->button.A.pressed() || s_dev->button.B.pressed()) break;
        delay(20);
    }
}

static bool as_confirm(const char* line1, const char* line2, const char* btnA, const char* btnB)
{
    LGFX_Class& lcd = s_dev->Lcd;
    MK_TUI::clearScreen(lcd);
    MK_TUI::drawHeader(lcd, "App Store");
    lcd.setFont(&fonts::efontCN_16);
    lcd.setTextColor((uint32_t)MK_PAL::TEXT_PRI, (uint32_t)MK_PAL::BLACK);
    lcd.setCursor(MK_LAYOUT::PAD, 96);  lcd.printf("%s", line1);
    lcd.setTextColor((uint32_t)MK_PAL::ACCENT, (uint32_t)MK_PAL::BLACK);
    lcd.setCursor(MK_LAYOUT::PAD, 118); lcd.printf("%s", line2);
    MK_TUI::drawFooter(lcd, btnA, btnB);
    while (true) {
        s_dev->button.update(); s_dev->button.tick();
        if (s_dev->button.A.pressed()) return true;
        if (s_dev->button.B.pressed()) return false;
        delay(20);
    }
}

/* ── WiFi (mirrors firmware_update) ─────────────────────────────────────── */
static bool as_wifi_connect()
{
    char ssid[33] = {}, pass[65] = {};
    persist_get_str(PKEY_WIFI_SSID, ssid, sizeof(ssid), "");
    persist_get_str(PKEY_WIFI_PASS, pass, sizeof(pass), "");
    if (ssid[0] == '\0') { as_modal("No saved WiFi", "Connect in Settings first", MK_PAL::ERR); return false; }
    if (s_dev->wifi.isConnected()) return true;
    as_status("Connecting WiFi...", MK_PAL::ACCENT);
    s_dev->wifi.begin();
    s_dev->wifi.connect(ssid, pass, 20000);
    while (true) {
        s_dev->wifi.update();
        if (s_dev->wifi.isConnected()) return true;
        if (s_dev->wifi.getState() == WiFi_Class::State::FAILED) { as_modal("WiFi failed", ssid, MK_PAL::ERR); return false; }
        s_dev->button.update(); s_dev->button.tick();
        if (s_dev->button.B.pressed()) { s_dev->wifi.disconnect(); return false; }
        delay(50);
    }
}

/* ── HTTP GET into a sink ───────────────────────────────────────────────────
 * TLS is not what makes the store trustworthy: the catalog is Ed25519-signed
 * and pins the size and SHA-256 of every file it lists, so a MITM can at worst
 * withhold content (which pinning a CA would not prevent either). setInsecure
 * therefore stays — pinning GitHub's rotating CA would only risk breaking the
 * store on a certificate change.
 *
 * The request is HTTP/1.0, so the server cannot answer with chunked transfer
 * encoding; a response that is chunked or content-encoded anyway is refused
 * rather than misread. The body may not exceed `max` bytes. */
enum AsFetch { AS_F_OK = 0, AS_F_NET, AS_F_HTTP, AS_F_TOO_LARGE, AS_F_ENCODING, AS_F_IO };

struct AsSink { virtual bool put(const uint8_t* d, size_t n) = 0; };

struct AsRamSink : AsSink {
    uint8_t* buf; size_t cap; size_t len = 0;
    AsRamSink(uint8_t* b, size_t c) : buf(b), cap(c) {}
    bool put(const uint8_t* d, size_t n) override {
        if (n > cap - len) return false;
        memcpy(buf + len, d, n); len += n; return true;
    }
};

struct AsFileSink : AsSink {
    File& f; mbedtls_sha256_context sha; size_t len = 0;
    explicit AsFileSink(File& file) : f(file) { mbedtls_sha256_init(&sha); mbedtls_sha256_starts_ret(&sha, 0); }
    ~AsFileSink() { mbedtls_sha256_free(&sha); }
    bool put(const uint8_t* d, size_t n) override {
        if (f.write(d, n) != n) return false;
        mbedtls_sha256_update_ret(&sha, d, n); len += n; return true;
    }
    void digest(uint8_t out[32]) { mbedtls_sha256_finish_ret(&sha, out); }
};

static AsFetch as_fetch(const char* url, AsSink& sink, size_t max)
{
    WiFiClientSecure client; client.setInsecure();
    HTTPClient http; http.setConnectTimeout(8000); http.setTimeout(12000);
    http.useHTTP10(true);
    if (!http.begin(client, url)) return AS_F_NET;
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    static const char* hdrs[] = { "Transfer-Encoding", "Content-Encoding" };
    http.collectHeaders(hdrs, 2);
    int code = http.GET();
    if (code != HTTP_CODE_OK) { http.end(); return code < 0 ? AS_F_NET : AS_F_HTTP; }
    String te = http.header("Transfer-Encoding"), ce = http.header("Content-Encoding");
    if (te.length() || (ce.length() && !ce.equalsIgnoreCase("identity"))) { http.end(); return AS_F_ENCODING; }
    int total = http.getSize();                   /* -1: no Content-Length, read to close */
    if (total > 0 && (size_t)total > max) { http.end(); return AS_F_TOO_LARGE; }

    WiFiClient* stream = http.getStreamPtr();
    static uint8_t buf[2048];
    size_t done = 0; uint32_t idle = millis(); AsFetch rc = AS_F_OK;
    while (http.connected() && (total < 0 || done < (size_t)total)) {
        size_t avail = stream->available();
        if (avail) {
            size_t want = avail < sizeof(buf) ? avail : sizeof(buf);
            if (total > 0 && want > (size_t)total - done) want = (size_t)total - done;
            int n = stream->readBytes(buf, want);
            if (n <= 0) break;
            if ((size_t)n > max - done) { rc = AS_F_TOO_LARGE; break; }
            if (!sink.put(buf, n))      { rc = AS_F_IO; break; }
            done += n; idle = millis();
        } else { if (millis() - idle > 15000) { rc = AS_F_NET; break; } delay(10); }
    }
    http.end();
    if (rc == AS_F_OK && total > 0 && done != (size_t)total) rc = AS_F_NET;   /* cut short */
    return rc;
}

static const char* as_fetch_reason(AsFetch r)
{
    switch (r) {
    case AS_F_HTTP:      return "server error";
    case AS_F_TOO_LARGE: return "file too large";
    case AS_F_ENCODING:  return "unsupported response";
    case AS_F_IO:        return "SD write error";
    default:             return "network error";
    }
}

/* ── SD helpers ─────────────────────────────────────────────────────────── */
static void as_mkdir(const char* path) { if (!SD_MMC.exists(path)) SD_MMC.mkdir(path); }

/* First entry of a directory (full path into out), or false when empty. Used
 * instead of iterating, because the callers delete/move what they find. */
static bool as_first_entry(const char* dir, char* out, size_t n, bool* is_dir)
{
    File d = SD_MMC.open(dir);
    if (!d || !d.isDirectory()) { if (d) d.close(); return false; }
    File e = d.openNextFile();
    bool found = e;
    if (found) {
        const char* p = e.path();
        if (p && p[0] == '/') snprintf(out, n, "%s", p);
        else                  snprintf(out, n, "%s/%s", dir, e.name());
        *is_dir = e.isDirectory();
        e.close();
    }
    d.close();
    return found;
}

static const char* as_basename(const char* p) { const char* s = strrchr(p, '/'); return s ? s + 1 : p; }

static bool as_rm_tree(const char* path, int depth = 0)
{
    if (!SD_MMC.exists(path)) return true;
    File f = SD_MMC.open(path);
    bool dir = f && f.isDirectory();
    if (f) f.close();
    if (!dir) return SD_MMC.remove(path);
    if (depth > 6) return false;
    char child[128]; bool cdir;
    while (as_first_entry(path, child, sizeof(child), &cdir))
        if (!as_rm_tree(child, depth + 1)) return false;
    return SD_MMC.rmdir(path);
}

/* After a swap: move files the app keeps in its own dir (anything the store
 * does not manage) from the previous install into the new one, then drop the
 * previous install. Safe to repeat after an interruption. */
static bool as_carry_over(const char* id)
{
    char old_dir[64], entry[128], dst[128]; bool is_dir;
    snprintf(old_dir, sizeof(old_dir), "%s/%s", AS_OLD_ROOT, id);
    static const char* managed[] = { "app.elf", "app.elf.sig", "manifest.ini" };
    for (const char* m : managed) {
        snprintf(entry, sizeof(entry), "%s/%s", old_dir, m);
        if (SD_MMC.exists(entry) && !SD_MMC.remove(entry)) return false;
    }
    while (as_first_entry(old_dir, entry, sizeof(entry), &is_dir)) {
        snprintf(dst, sizeof(dst), "/apps/%s/%s", id, as_basename(entry));
        bool ok = SD_MMC.exists(dst) ? as_rm_tree(entry) : SD_MMC.rename(entry, dst);
        if (!ok) return false;
    }
    return SD_MMC.rmdir(old_dir);
}

/* Finish or roll back an install that was interrupted (power loss, crash).
 * /.appstore/old/<id> exists only between "move the old app away" and "drop
 * it": if /apps/<id> is missing the new app never landed, so put the old one
 * back; otherwise the swap completed and only the clean-up is left. */
void app_store_recover(void)
{
    if (!SD_MMC.exists(AS_STAGE_ROOT)) return;
    as_rm_tree(AS_NEW_ROOT);
    char entry[128], live[96]; bool is_dir;
    while (as_first_entry(AS_OLD_ROOT, entry, sizeof(entry), &is_dir)) {
        const char* id = as_basename(entry);
        snprintf(live, sizeof(live), "/apps/%s", id);
        bool ok;
        if (!is_dir)                    ok = SD_MMC.remove(entry);
        else if (!SD_MMC.exists(live)) { as_mkdir("/apps"); ok = SD_MMC.rename(entry, live); }
        else                            ok = as_carry_over(id);
        if (!ok) { log_e("app_store: recovery stuck on %s", entry); break; }
    }
}

/* ── Catalog ────────────────────────────────────────────────────────────── */
/* Read an installed app's version= line (empty if not installed). */
static void installed_version(const char* id, char* out, size_t n)
{
    out[0] = 0;
    char path[80];
    snprintf(path, sizeof(path), "/apps/%s/manifest.ini", id);
    File f = SD_MMC.open(path, FILE_READ);
    if (!f) return;
    char line[64];
    while (f.available()) {
        int len = f.readBytesUntil('\n', line, sizeof(line) - 1);
        line[len] = 0;
        if (!strncmp(line, "version=", 8)) {
            strncpy(out, line + 8, n - 1); out[n - 1] = 0;
            char* nl = strpbrk(out, "\r\n"); if (nl) *nl = 0;
            break;
        }
    }
    f.close();
}

static void as_mark_states()
{
    char ver[16];
    for (int i = 0; i < s_napps; ++i) {
        StoreApp& a = s_apps[i];
        bool ok;
        a.fw_ok = as_version_cmp(MEOWGOTCHI_FW_VERSION, a.min_fw, &ok) >= 0 && ok;
        installed_version(a.id, ver, sizeof(ver));
        if (!ver[0]) { a.state = AS_NEW; continue; }
        int c = as_version_cmp(ver, a.version, &ok);
        a.state = !ok ? (strcmp(ver, a.version) ? AS_UPDATE : AS_INSTALLED)
                : c < 0 ? AS_UPDATE : c > 0 ? AS_NEWER : AS_INSTALLED;
    }
}

/* Fetch, authenticate and parse the catalog into s_apps. */
static bool as_load_catalog()
{
    as_status("Fetching catalog...", MK_PAL::ACCENT);
    uint8_t* buf = (uint8_t*)heap_caps_malloc(AS_CATALOG_MAX_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) { as_modal("Out of memory", "", MK_PAL::ERR); return false; }
    AsRamSink cat(buf, AS_CATALOG_MAX_BYTES);
    uint8_t sig[AS_SIG_BYTES];
    AsRamSink sigsink(sig, sizeof(sig));
    AsFetch r = as_fetch(AS_CATALOG, cat, AS_CATALOG_MAX_BYTES);
    if (r == AS_F_OK) r = as_fetch(AS_CATALOG_SIG, sigsink, sizeof(sig));
    if (r != AS_F_OK) {
        heap_caps_free(buf);
        if (r == AS_F_TOO_LARGE) as_modal("Catalog too large", "Update firmware to use the store", MK_PAL::ERR);
        else                     as_modal("Catalog fetch failed", as_fetch_reason(r), MK_PAL::ERR);
        return false;
    }

    as_status("Verifying catalog...", MK_PAL::ACCENT);
    if (cat.len == 0 || sigsink.len != sizeof(sig) || !meow_app_verify(buf, cat.len, sig, sizeof(sig))) {
        heap_caps_free(buf);
        as_modal("Catalog not trusted", "Bad signature - try again later", MK_PAL::ERR);
        return false;
    }

    AsCatalogInfo info;
    AsCatalogError e = as_catalog_parse((const char*)buf, cat.len, s_apps, AS_MAX_APPS, &s_napps, &info);
    heap_caps_free(buf);
    if (e == AS_CAT_SCHEMA) { as_modal("Catalog format unsupported", "Update firmware to use the store", MK_PAL::ERR); return false; }
    if (e != AS_CAT_OK)     { as_modal("Catalog unreadable", "", MK_PAL::ERR); return false; }

    /* Rollback guard: a stale (but validly signed) catalog could offer old,
     * since-fixed app versions. Only ever move forward. */
    uint32_t seen = persist_get_u32(PKEY_STORE_SEQ, 0);
    if (info.seq < seen) { s_napps = 0; as_modal("Catalog is outdated", "Older than one seen before", MK_PAL::ERR); return false; }
    if (info.seq > seen) persist_set_u32(PKEY_STORE_SEQ, info.seq);

    if (info.overflow || info.invalid) {
        char l1[40], l2[48];
        snprintf(l1, sizeof(l1), "Showing %d of %d apps", s_napps, info.entries);
        if (info.invalid) snprintf(l2, sizeof(l2), "%d invalid entr%s skipped", info.invalid, info.invalid == 1 ? "y" : "ies");
        else              snprintf(l2, sizeof(l2), "Store lists max %d apps", AS_MAX_APPS);
        as_modal(l1, l2, MK_PAL::WARN);
    }
    if (s_napps == 0) { as_modal("No apps in catalog", "", MK_PAL::WARN); return false; }
    as_mark_states();
    return true;
}

/* ── Install: stage → check size/SHA-256 → verify signature → swap. ─────── */
static bool as_download(const char* rel, const char* path, uint32_t size,
                        const uint8_t* sha256, const char* what)
{
    char url[192], l2[64];
    snprintf(url, sizeof(url), "%s%s", AS_BASE, rel);
    File f = SD_MMC.open(path, FILE_WRITE);
    if (!f) { as_modal("Install failed", "SD write error", MK_PAL::ERR); return false; }
    AsFileSink sink(f);
    AsFetch r = as_fetch(url, sink, size);
    f.close();
    if (r != AS_F_OK) {
        snprintf(l2, sizeof(l2), "%s: %s", what, as_fetch_reason(r));
        as_modal("Download failed", l2, MK_PAL::ERR);
        return false;
    }
    uint8_t got[32];
    sink.digest(got);
    if (sink.len != size || (sha256 && memcmp(got, sha256, 32))) {
        snprintf(l2, sizeof(l2), "%s does not match catalog", what);
        as_modal("Download corrupted", l2, MK_PAL::ERR);
        return false;
    }
    return true;
}

enum AsVerify { AS_V_OK = 0, AS_V_BAD_SIG, AS_V_NO_MEM, AS_V_IO };

static AsVerify as_verify_elf(const char* elf_path, const char* sig_path)
{
    File ef = SD_MMC.open(elf_path, FILE_READ);
    File sf = SD_MMC.open(sig_path, FILE_READ);
    AsVerify v = AS_V_IO;
    if (ef && sf && sf.size() == AS_SIG_BYTES) {
        size_t elen = ef.size();
        uint8_t* ebuf = (uint8_t*)heap_caps_malloc(elen ? elen : 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        uint8_t  sig[AS_SIG_BYTES];
        if (!ebuf)                                                                 v = AS_V_NO_MEM;
        else if (ef.read(ebuf, elen) != elen || sf.read(sig, sizeof(sig)) != sizeof(sig)) v = AS_V_IO;
        else v = meow_app_verify(ebuf, elen, sig, sizeof(sig)) ? AS_V_OK : AS_V_BAD_SIG;
        if (ebuf) heap_caps_free(ebuf);
    }
    if (ef) ef.close();
    if (sf) sf.close();
    return v;
}

static bool as_install(const StoreApp& a)
{
    char stage[64], live[48], old[64], elf_p[96], sig_p[96], man_p[96];
    snprintf(stage, sizeof(stage), "%s/%s", AS_NEW_ROOT, a.id);
    snprintf(live,  sizeof(live),  "/apps/%s", a.id);
    snprintf(old,   sizeof(old),   "%s/%s", AS_OLD_ROOT, a.id);
    snprintf(elf_p, sizeof(elf_p), "%s/app.elf",      stage);
    snprintf(sig_p, sizeof(sig_p), "%s/app.elf.sig",  stage);
    snprintf(man_p, sizeof(man_p), "%s/manifest.ini", stage);

    /* 1. Stage. Nothing under /apps is touched until everything checks out. */
    as_rm_tree(stage);
    as_mkdir(AS_STAGE_ROOT); as_mkdir(AS_NEW_ROOT); as_mkdir(AS_OLD_ROOT);
    if (!SD_MMC.mkdir(stage)) { as_modal("Install failed", "SD write error", MK_PAL::ERR); return false; }

    as_status("Downloading app...", MK_PAL::ACCENT);
    bool ok = as_download(a.elf, elf_p, a.elf_size, a.elf_sha256, "app.elf") &&
              as_download(a.sig, sig_p, AS_SIG_BYTES, nullptr, "signature") &&
              as_download(a.manifest, man_p, a.man_size, a.man_sha256, "manifest");
    if (!ok) { as_rm_tree(stage); return false; }

    /* 2. Verify the detached Ed25519 signature — the runtime check elf_runner
     *    repeats on every launch, done here so a bad app is never installed. */
    as_status("Verifying signature...", MK_PAL::ACCENT);
    AsVerify v = as_verify_elf(elf_p, sig_p);
    if (v != AS_V_OK) {
        as_rm_tree(stage);
        if (v == AS_V_BAD_SIG)     as_modal("Signature invalid", "App rejected (not trusted)", MK_PAL::ERR);
        else if (v == AS_V_NO_MEM) as_modal("Out of memory", "Could not check the signature", MK_PAL::ERR);
        else                       as_modal("Install failed", "SD read error", MK_PAL::ERR);
        return false;
    }

    /* 3. Swap: two directory renames. Whatever happens, either the previous
     *    install or the new one is in place (app_store_recover finishes the
     *    job after a power loss between the two renames). */
    as_mkdir("/apps");
    bool had_old = SD_MMC.exists(live);
    if (had_old && (!as_rm_tree(old) || !SD_MMC.rename(live, old))) {
        as_rm_tree(stage);
        as_modal("Install failed", "SD write error", MK_PAL::ERR);
        return false;
    }
    if (!SD_MMC.rename(stage, live)) {
        if (had_old) SD_MMC.rename(old, live);
        as_rm_tree(stage);
        as_modal("Install failed", "SD write error", MK_PAL::ERR);
        return false;
    }
    if (had_old && !as_carry_over(a.id)) log_w("app_store: clean-up of %s deferred", old);
    return true;
}

/* ── Browse list + main flow. ───────────────────────────────────────────── */
static void as_state_label(const StoreApp& a, char* out, size_t n)
{
    if (!a.fw_ok) { snprintf(out, n, "v%s  needs FW %s", a.version, a.min_fw); return; }
    const char* s = a.state == AS_INSTALLED ? "installed" : a.state == AS_UPDATE ? "UPDATE"
                  : a.state == AS_NEWER ? "newer installed" : "install";
    snprintf(out, n, "v%s  %s", a.version, s);
}

static void as_draw_list(int sel, int top)
{
    LGFX_Class& lcd = s_dev->Lcd;
    MK_TUI::clearScreen(lcd);
    MK_TUI::drawHeader(lcd, "App Store");
    const int rows = 5;
    for (int r = 0; r < rows && top + r < s_napps; ++r) {
        int i = top + r;
        char sub[48];
        as_state_label(s_apps[i], sub, sizeof(sub));
        MK_TUI::drawMenuItem(lcd, r, s_apps[i].name, sub, i == sel);
    }
    MK_TUI::drawFooter(lcd, "Install", "Exit");
}

void app_store_run(DEVICES* dev)
{
    s_dev = dev;
    app_store_recover();
    if (!as_wifi_connect()) return;
    if (!as_load_catalog()) return;

    int sel = 0, top = 0;
    const int rows = 5;
    for (;;) {
        as_draw_list(sel, top);
        /* input */
        bool up = false, down = false, a = false, b = false;
        while (!up && !down && !a && !b) {
            s_dev->button.update(); s_dev->button.tick();
            up   = s_dev->button.Up.pressed();
            down = s_dev->button.Down.pressed();
            a    = s_dev->button.A.pressed();
            b    = s_dev->button.B.pressed();
            if (s_dev->button.B.isLongPress()) b = true;
            delay(20);
        }
        if (b) break;
        if (up   && sel > 0)            --sel;
        if (down && sel < s_napps - 1)  ++sel;
        if (sel < top)            top = sel;
        if (sel > top + rows - 1) top = sel - rows + 1;
        if (a) {
            const StoreApp& app = s_apps[sel];
            char l2[64];
            if (!app.fw_ok) {
                snprintf(l2, sizeof(l2), "Needs firmware %s or newer", app.min_fw);
                as_modal(app.name, l2, MK_PAL::WARN);
                continue;
            }
            if (app.state == AS_INSTALLED) {
                if (!as_confirm(app.name, "Already installed - reinstall?", "Yes", "No")) continue;
            } else if (app.state == AS_NEWER) {
                snprintf(l2, sizeof(l2), "Newer installed - get v%s?", app.version);
                if (!as_confirm(app.name, l2, "Yes", "No")) continue;
            } else {
                snprintf(l2, sizeof(l2), "by %s  v%s", app.author, app.version);
                if (!as_confirm(app.name, l2, "Install", "Back")) continue;
            }
            if (as_install(app)) {
                native_apps_scan();                 /* refresh launcher tiles */
                as_mark_states();
                as_modal("Installed", app.name, MK_PAL::OK);
            }
        }
    }
    native_apps_scan();
}
