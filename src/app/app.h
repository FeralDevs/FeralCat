/**
 * @file app.h
 * @brief Native app registry — install apps + the built-in app table.
 *
 * Built-in apps are identified by their Mooncake name (setAppInfo().name, also
 * the Apps-menu id), never by position. APP_BUILTINS binds that key to the
 * menu icon and a FIXED Meow-XP bit (the "opened at least once" mask persisted
 * in NVS + /system/xp.txt). Install order only decides the menu order.
 *
 * ADDING AN APP:
 *   1. Add installApp() call in registerAllApps() below (menu position).
 *   2. Add an APP_BUILTINS[] row: { name, icon, next free xp_bit }.
 *
 * XP-bit rule: NEVER reuse or renumber a bit — it would grant or hide the
 * first-open bonus on existing saves. A removed app keeps its bit retired
 * (leave a comment); new apps take the next free one (next: 12, max 31).
 * SD apps (native ELF / Lua) don't use bits — see meow_xp_app_open_key().
 */
#pragma once

/* ── BSP ── */
#include "../bsp/devices.h"

/* ── LVGL icon declarations ── */
#include "../ui/ui.h"

/* ── All native app headers (app_01 ~ app_15) ── */
#include "app_01/dino.h"        /* Dino         */
#include "app_02/matrix_rain.h" /* Matrix Rain  */
#include "app_03/vu_meter.h"    /* VU Meter     */
#include "app_04/retro_tv.h"    /* Retro TV     */
#include "app_05/pc_monitor.h"  /* PC Monitor   */
#include "app_06/air_mouse.h"   /* Air Mouse    */
#include "app_07/ble_spam.h"    /* BLE Spam     */
#include "app_08/badusb.h"      /* Bad USB      */
#include "app_09/infrared.h"    /* Infrared     */
#include "app_10/app_10.h"      /* MeowGotchi    */
#include "app_18/app_18.h"      /* Script Runner     */
#include "app_lua/app_lua.h"    /* SD-installed Lua apps */

#include <mooncake.h>
#include <memory>
#include <cstring>

/* Menu-tile icons defined in src/ui/images/ but not declared in ui.h. */
extern "C" const lv_img_dsc_t ui_img_wifispam_png;
extern "C" const lv_img_dsc_t ui_img_usb_msc_png;

/* FeralCat app icons (docs/branding → src/ui/images/ui_img_ic_*.c). */
extern "C" const lv_img_dsc_t ui_img_ic_meowgotchi;
extern "C" const lv_img_dsc_t ui_img_ic_wifianalyzer;
extern "C" const lv_img_dsc_t ui_img_ic_deauth;
extern "C" const lv_img_dsc_t ui_img_ic_rogueradar;
extern "C" const lv_img_dsc_t ui_img_ic_blespam;
extern "C" const lv_img_dsc_t ui_img_ic_probe;
extern "C" const lv_img_dsc_t ui_img_ic_tracker;

/**
 * @brief Register active apps into Mooncake (order = menu order only; icons and
 *        XP bits come from APP_BUILTINS by name).
 */
inline MOONCAKE::APPS::AppLua* registerAllApps(mooncake::Mooncake& mc, DEVICES* dev,
                                               bool luaEnabled)
{
    /* Menu visual order: left → right, top → bottom (app_01 … app_15) */
    mc.installApp(std::make_unique<MOONCAKE::APPS::App01>(dev));     /* app_01  Dino         */
    mc.installApp(std::make_unique<MOONCAKE::APPS::App02>(dev));     /* app_02  Matrix Rain  */
    mc.installApp(std::make_unique<MOONCAKE::APPS::App03>(dev));     /* app_03  VU Meter     */
    mc.installApp(std::make_unique<MOONCAKE::APPS::App04>(dev));     /* app_04  Retro TV     */
    mc.installApp(std::make_unique<MOONCAKE::APPS::PCMonitor>(dev)); /* app_05  PC Monitor   */
    mc.installApp(std::make_unique<MOONCAKE::APPS::App06>(dev));     /* app_06  Air Mouse    */
    mc.installApp(std::make_unique<MOONCAKE::APPS::App07>(dev));     /* app_07  BLE Spam     */
    mc.installApp(std::make_unique<MOONCAKE::APPS::AppBadUSB>(dev)); /* app_08  Bad USB      */
    mc.installApp(std::make_unique<MOONCAKE::APPS::App09>(dev));     /* app_09  Infrared     */
    mc.installApp(std::make_unique<MOONCAKE::APPS::App10>(dev));     /* app_10  MeowGotchi   */
    mc.installApp(std::make_unique<MOONCAKE::APPS::App18>(dev));     /* app_18  Script Runner */
    /* Lua installable-app platform — opt-in (Settings ▸ Features). When off it is
     * not installed at all: no App-manager tile, no /apps scan, no Lua behavior
     * (every launcher hook is gated on this returned pointer). Still compiled in. */
    if (!luaEnabled) return nullptr;
    auto luaHost = std::make_unique<MOONCAKE::APPS::AppLua>(dev);
    auto* luaHostPtr = luaHost.get();
    mc.installApp(std::move(luaHost));                            /* Lua app manager */
    return luaHostPtr;
}

/**
 * @brief Built-in app table: Mooncake name → menu icon + fixed XP bit.
 *        Bits 0-11 are the menu indices from before this table existed, so
 *        existing saves keep their history. See the XP-bit rule at the top.
 */
struct BuiltinApp {
    const char* key;      /* Mooncake app name (getAppInfo().name) */
    const void* icon;     /* Apps-menu tile icon                   */
    int8_t      xp_bit;   /* Meow-XP first-open bit, 0..31, FIXED  */
};

static constexpr BuiltinApp APP_BUILTINS[] = {
    { "Dino",         &ui_img_dino_png,         0 },  /* app_01 */
    { "Matrix Rain",  &ui_img_matrix_rain_png,  1 },  /* app_02 */
    { "VU Meter",     &ui_img_vu_meter_png,     2 },  /* app_03 */
    { "Retro TV",     &ui_img_retro_tv_png,     3 },  /* app_04 */
    { "PCMonitor",    &ui_img_pc_montior_png,   4 },  /* app_05 */
    { "Air Mouse",    &ui_img_air_mouse_png,    5 },  /* app_06 */
    { "BLE Spam",     &ui_img_ble_spam_png,     6 },  /* app_07 */
    { "Bad USB",      &ui_img_badusb_png,       7 },  /* app_08 */
    { "Infrared",     &ui_img_infrared_png,     8 },  /* app_09 */
    { "MeowGotchi",   &ui_img_ic_meowgotchi,    9 },  /* app_10 */
    { "ScriptRunner", &ui_img_webserial_png,   10 },  /* app_18 */
    { "App manager",  &ui_img_webserial_png,   11 },  /* Lua manager (opt-in) */
    /* next free xp_bit: 12 */
};

/* Compile-time guard: every xp_bit in 0..31 and used once. */
constexpr bool builtin_xp_bits_ok()
{
    uint32_t used = 0;
    for (const BuiltinApp& a : APP_BUILTINS) {
        if (a.xp_bit < 0 || a.xp_bit > 31 || (used & (1u << a.xp_bit))) return false;
        used |= 1u << a.xp_bit;
    }
    return true;
}
static_assert(builtin_xp_bits_ok(), "APP_BUILTINS: xp_bit out of range or reused");

/* Built-in app by Mooncake name, or nullptr (unknown → no icon, no XP bit). */
inline const BuiltinApp* builtin_app_find(const char* key)
{
    if (!key) return nullptr;
    for (const BuiltinApp& a : APP_BUILTINS)
        if (!strcmp(a.key, key)) return &a;
    return nullptr;
}

/* Map a manifest icon= name to a built-in icon for native SD apps.
 * Unknown/empty names fall back to a generic icon. */
inline const void* native_icon_by_name(const char* name)
{
    if (name && name[0]) {
        /* FeralCat per-app icons */
        if (!strcmp(name, "wifianalyzer")) return &ui_img_ic_wifianalyzer;
        if (!strcmp(name, "deauth"))       return &ui_img_ic_deauth;
        if (!strcmp(name, "rogueradar"))   return &ui_img_ic_rogueradar;
        if (!strcmp(name, "blespam"))      return &ui_img_ic_blespam;
        if (!strcmp(name, "probe"))        return &ui_img_ic_probe;
        if (!strcmp(name, "tracker"))      return &ui_img_ic_tracker;
        /* generic families (fallbacks) */
        if (!strcmp(name, "wifi"))     return &ui_img_wifispam_png;
        if (!strcmp(name, "wifikill")) return &ui_img_wifi_killer_png;
        if (!strcmp(name, "ble"))      return &ui_img_ble_spam_png;
        if (!strcmp(name, "music"))    return &ui_img_music_png;
        if (!strcmp(name, "retro_tv")) return &ui_img_retro_tv_png;
        if (!strcmp(name, "ir"))       return &ui_img_infrared_png;
        if (!strcmp(name, "usb"))      return &ui_img_badusb_png;
    }
    return &ui_img_webserial_png;   /* generic */
}
