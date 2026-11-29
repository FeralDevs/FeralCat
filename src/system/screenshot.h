/**
 * @file screenshot.h
 * @brief On-device screenshots from anywhere: hold A+B together for ~0.7 s.
 *
 * The ST7789 panel has no read line, so the framebuffer can't be read back — a
 * screenshot has to come from an off-screen copy of what's on screen. Sources,
 * highest priority first:
 *   1. an explicit sprite passed to screenshot_poll() — the app SDK passes the
 *      native ELF apps' canvas;
 *   2. the sprite a built-in MK_TUI app registered with screenshot_set_source();
 *   3. the active LVGL screen (home, menus, settings, LVGL apps), rendered off
 *      screen with lv_snapshot into a PSRAM buffer.
 * With none of those (apps that draw straight to the LCD) nothing is written and
 * a "not available here" notice is shown instead. Shots are saved as 24-bit BMP
 * to /screenshots/shot_NNNN.bmp on the SD card.
 *
 * The chord: A+B pressed together and held SCREENSHOT_HOLD_MS. Both are face
 * buttons, so it's one thumb across both (or two hands) — unlike the old
 * joystick Up+Down, which a single stick can't do (issue #22). From the moment
 * both are down the hold counts as a chord, not as input:
 *   - long-press is cancelled on A and B until they're released, so the hold
 *     never also reads as "hold B = exit" (which fires at 1 s);
 *   - further A/B press edges are swallowed until both are released.
 * The power button (single press = sleep) is not involved. NES gameplay reads the
 * pad through its own loop and never polls the chord, so A+B stays a game input.
 *
 * Callers:
 *   - Launcher, every loop (GUI and built-in-app state): screenshot_poll().
 *   - App SDK mk_input_poll() (native ELF apps run as a blocking takeover):
 *     screenshot_poll() with the SDK canvas.
 *   - Built-in apps with a full-frame canvas: screenshot_set_source() in onOpen,
 *     screenshot_set_source(nullptr) in onClose.
 *   - Launcher GUI + app SDK read A/B taps through screenshot_ab_pressed(), which
 *     holds a lone A/B press back for SCREENSHOT_GRACE_MS so pressing both
 *     "together" doesn't first act as a single tap. MeowGotchi and Script
 *     Runner do too; other built-in apps read A/B directly, so there only the
 *     second press of the pair is swallowed.
 */
#pragma once
#include "../bsp/devices.h"

#define SCREENSHOT_HOLD_MS   700   /* A+B hold before the shot fires   */
#define SCREENSHOT_GRACE_MS   80   /* lone A/B tap hold-back (chord window) */

/* screenshot_poll() results. */
enum {
    SHOT_NONE = 0,     /* chord didn't fire this call          */
    SHOT_SAVED,        /* written (message includes the name)  */
    SHOT_NO_SOURCE,    /* this screen has no off-screen copy   */
    SHOT_NO_SD,        /* no card, or it's exported over USB   */
    SHOT_FAILED,       /* out of memory or SD write error      */
};

/* screenshot_ab_pressed() buttons. */
#define SHOT_EDGE_A  0x01
#define SHOT_EDGE_B  0x02

/**
 * Register the sprite (lgfx::LGFX_Sprite*, as void* so this header doesn't pull in
 * LovyanGFX) that holds the current app frame; nullptr clears it. Must be a 16-bit
 * sprite. If it is 320x240 it is re-pushed at (0,0) after the confirmation flash,
 * otherwise the app is expected to redraw it on its next frame.
 */
void screenshot_set_source(void* sprite);

/**
 * Track the chord and, when it fires, capture + save. Call after
 * button.update()/tick(). `sprite` overrides the registered source (nullptr =
 * use it). `lvgl` = the active LVGL screen is what's visible (LVGL calls happen
 * here, so only pass true from the LVGL task). Sprite/no-source feedback is drawn
 * here; for an LVGL capture (or an LVGL-screen failure) the caller shows it —
 * screenshot_message() gives the text.
 */
int screenshot_poll(DEVICES* dev, void* sprite, bool lvgl);

/**
 * A/B press edge filtered for the chord — use instead of button.A/B.pressed().
 * `which` = SHOT_EDGE_A or SHOT_EDGE_B. Consumes the raw A/B edges (the other
 * button's edge is kept until it is asked for), so don't mix with pressed().
 */
bool screenshot_ab_pressed(DEVICES* dev, uint8_t which);

/** Short user-facing text for a screenshot_poll() result. */
const char* screenshot_message(int result);
