/**
 * @file screenshot.cpp
 * @brief On-device screenshot implementation (see screenshot.h).
 */
#include "screenshot.h"
#include <Arduino.h>
#include <SD_MMC.h>
#include <LovyanGFX.hpp>
#include <lvgl.h>
#include <esp_heap_caps.h>
#include "../bsp/button/Button.hpp"   /* Button_Class::PRESSED */
#include "usb_msc.h"                  /* usb_msc_is_active */
#include "system_sound.h"             /* shutter click */

static void*    s_source = nullptr;   /* registered built-in app sprite        */
static int      s_next   = 0;         /* rolling filename index                */
static char     s_name[20] = "";      /* last file written (for the message)   */

/* Chord state. s_chord latches from "both down" until both are released, so a
 * hold that drops one button for a moment still isn't treated as input. */
static bool     s_chord  = false;
static bool     s_both   = false;     /* A and B both down right now           */
static bool     s_fired  = false;     /* one shot per chord                    */
static uint32_t s_since  = 0;         /* when both went down                   */

/* Lone A/B taps held back for SCREENSHOT_GRACE_MS (screenshot_ab_pressed). */
static uint8_t  s_pend   = 0;
static uint8_t  s_ready  = 0;
static uint32_t s_pend_at[2]  = {0, 0};
static uint32_t s_ready_at[2] = {0, 0};

static void track_chord(DEVICES* dev)
{
    const bool a = dev->button.A.read() == Button_Class::PRESSED;
    const bool b = dev->button.B.read() == Button_Class::PRESSED;
    if (a && b) {
        if (!s_both) { s_both = true; s_since = millis(); }
        s_chord = true;
    } else {
        s_both = false;
        if (!a && !b) { s_chord = false; s_fired = false; }
    }
    if (s_chord) {
        /* Not input: no "hold B = exit", no A/B taps until both are released. */
        dev->button.A.cancelLongPress();
        dev->button.B.cancelLongPress();
        dev->button.A.hasChanged();
        dev->button.B.hasChanged();
    }
}

bool screenshot_ab_pressed(DEVICES* dev, uint8_t which)
{
    if (!dev) return false;
    track_chord(dev);
    const uint32_t now = millis();
    if (s_chord) {
        s_pend = s_ready = 0;
    } else {
        /* Grace counts from the press itself, so slow-polling apps don't add it
         * on top of their own loop time. */
        if (dev->button.A.pressed()) { s_pend |= SHOT_EDGE_A; s_pend_at[0] = dev->button.A.changedAt(); }
        if (dev->button.B.pressed()) { s_pend |= SHOT_EDGE_B; s_pend_at[1] = dev->button.B.changedAt(); }
        for (int i = 0; i < 2; i++) {
            const uint8_t bit = (uint8_t)(1u << i);
            if (!(s_pend & bit) || now - s_pend_at[i] < SCREENSHOT_GRACE_MS) continue;
            s_pend  &= ~bit;
            s_ready |= bit;
            s_ready_at[i] = now;
        }
    }
    /* A tap nobody asked for within 250 ms (the app ignores that button on
     * this page) is dropped, like a raw edge read after the button is up. */
    const int  i   = (which == SHOT_EDGE_B) ? 1 : 0;
    const bool hit = (s_ready & which) && now - s_ready_at[i] < 250;
    s_ready &= ~which;
    return hit;
}

void screenshot_set_source(void* sprite) { s_source = sprite; }

/* Write an RGB565 buffer as a 24-bit BMP. `swapped` = bytes stored big-endian
 * (LovyanGFX sprites); LVGL's buffer is native order (LV_COLOR_16_SWAP 0). */
static bool write_bmp(File& f, const uint16_t* fb, int W, int H, bool swapped)
{
    const int row = W * 3;
    const int pad = (4 - (row % 4)) % 4;
    const int img = (row + pad) * H;
    const int off = 54;
    uint8_t hdr[54] = {0};
    hdr[0] = 'B'; hdr[1] = 'M';
    uint32_t fsz = off + img;   memcpy(&hdr[2],  &fsz, 4);
    uint32_t o   = off;         memcpy(&hdr[10], &o,   4);
    uint32_t ih  = 40;          memcpy(&hdr[14], &ih,  4);
    int32_t  w = W, h = H;      memcpy(&hdr[18], &w, 4); memcpy(&hdr[22], &h, 4);
    uint16_t planes = 1, bpp = 24; memcpy(&hdr[26], &planes, 2); memcpy(&hdr[28], &bpp, 2);
    if (f.write(hdr, 54) != 54) return false;

    uint8_t* line = (uint8_t*)malloc(row + pad);
    if (!line) return false;
    memset(line, 0, row + pad);
    bool ok = true;
    for (int y = H - 1; y >= 0 && ok; y--) {           /* BMP is bottom-up */
        for (int x = 0; x < W; x++) {
            uint16_t p = fb[y * W + x];
            if (swapped) p = (uint16_t)((p >> 8) | (p << 8));   /* → RGB565 */
            line[x*3+0] = (uint8_t)(( p        & 0x1F) << 3);   /* B */
            line[x*3+1] = (uint8_t)(((p >> 5)  & 0x3F) << 2);   /* G */
            line[x*3+2] = (uint8_t)(((p >> 11) & 0x1F) << 3);   /* R */
        }
        if ((int)f.write(line, row + pad) != row + pad) ok = false;
    }
    free(line);
    return ok;
}

static int save(const uint16_t* fb, int W, int H, bool swapped)
{
    /* USB mass storage hands the card to the host — writing would corrupt it. */
    if (usb_msc_is_active() || SD_MMC.cardType() == CARD_NONE) return SHOT_NO_SD;
    if (!SD_MMC.exists("/screenshots")) SD_MMC.mkdir("/screenshots");

    char path[40];
    for (; s_next < 10000; s_next++) {
        snprintf(path, sizeof(path), "/screenshots/shot_%04d.bmp", s_next);
        if (!SD_MMC.exists(path)) break;
    }
    if (s_next >= 10000) return SHOT_FAILED;
    File f = SD_MMC.open(path, FILE_WRITE);
    if (!f) return SHOT_FAILED;
    bool ok = write_bmp(f, fb, W, H, swapped);
    f.close();
    if (!ok) { SD_MMC.remove(path); return SHOT_FAILED; }
    snprintf(s_name, sizeof(s_name), "shot_%04d.bmp", s_next++);
    Serial.printf("[Shot] Saved %s (%dx%d)\n", path, W, H);
    return SHOT_SAVED;
}

static int capture_sprite(lgfx::LGFX_Sprite* spr)
{
    const uint16_t* fb = (const uint16_t*)spr->getBuffer();
    int W = spr->width(), H = spr->height();
    if (!fb || W <= 0 || H <= 0 || spr->getColorDepth() != lgfx::rgb565_2Byte)
        return SHOT_NO_SOURCE;
    return save(fb, W, H, true);
}

/* Render the active LVGL screen off-screen into PSRAM (~150 KB), save, free.
 * The top layer (toasts) isn't part of the screen, so it's not in the shot. */
static int capture_lvgl(void)
{
    lv_obj_t* scr = lv_scr_act();
    if (!scr) return SHOT_NO_SOURCE;
    const uint32_t need = lv_snapshot_buf_size_needed(scr, LV_IMG_CF_TRUE_COLOR);
    if (!need) return SHOT_FAILED;
    void* buf = heap_caps_malloc(need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) return SHOT_FAILED;
    int r = SHOT_FAILED;
    lv_img_dsc_t dsc;
    if (lv_snapshot_take_to_buf(scr, LV_IMG_CF_TRUE_COLOR, &dsc, buf, need) == LV_RES_OK)
        r = save((const uint16_t*)dsc.data, dsc.header.w, dsc.header.h, LV_COLOR_16_SWAP != 0);
    heap_caps_free(buf);
    return r;
}

/* Put the app frame back after drawing feedback over it. A full-screen sprite is
 * re-pushed; smaller ones are scaled game buffers that repaint every frame, and
 * without a sprite the feedback stays until the app next repaints that area. */
static void restore(DEVICES* dev, lgfx::LGFX_Sprite* spr)
{
    if (spr && spr->width() == dev->Lcd.width() && spr->height() == dev->Lcd.height())
        spr->pushSprite(&dev->Lcd, 0, 0);
}

/* Success: a brief white frame around the panel. */
static void flash_border(DEVICES* dev, lgfx::LGFX_Sprite* spr)
{
    auto& lcd = dev->Lcd;
    const int W = lcd.width(), H = lcd.height();
    for (int i = 0; i < 4; i++) lcd.drawRect(i, i, W - 2 * i, H - 2 * i, (uint16_t)0xFFFF);
    delay(150);
    restore(dev, spr);
}

/* Failure / not available: a short banner. Font + text style are saved and put
 * back — direct-LCD apps often set them once in onOpen. */
static void notice(DEVICES* dev, lgfx::LGFX_Sprite* spr, const char* msg)
{
    auto& lcd = dev->Lcd;
    const lgfx::TextStyle style = lcd.getTextStyle();
    const lgfx::IFont* font = lcd.getFont();
    lcd.fillRoundRect(20, 98, lcd.width() - 40, 44, 8, (uint16_t)0x2945);
    lcd.drawRoundRect(20, 98, lcd.width() - 40, 44, 8, (uint16_t)0xF800);
    lcd.setFont(&fonts::efontCN_16);
    lcd.setTextSize(1);
    lcd.setTextDatum(lgfx::middle_center);
    lcd.setTextColor((uint16_t)0xFFFF);
    lcd.drawString(msg, lcd.width() / 2, 120);
    lcd.setFont(font);
    lcd.setTextStyle(style);
    delay(900);
    restore(dev, spr);
}

int screenshot_poll(DEVICES* dev, void* sprite, bool lvgl)
{
    if (!dev) return SHOT_NONE;
    track_chord(dev);
    if (!s_both || s_fired || millis() - s_since < SCREENSHOT_HOLD_MS) return SHOT_NONE;
    s_fired = true;

    lgfx::LGFX_Sprite* spr = (lgfx::LGFX_Sprite*)(sprite ? sprite : s_source);
    int r;
    if (spr)       r = capture_sprite(spr);
    else if (lvgl) r = capture_lvgl();
    else           r = SHOT_NO_SOURCE;

    Serial.printf("[Shot] %s\n", screenshot_message(r));
    if (r == SHOT_SAVED) system_sound_play_button();   /* shutter click (Key Tone setting) */
    /* LVGL screens: the caller shows a toast (LVGL owns the panel there). */
    if (spr || !lvgl) {
        if (r == SHOT_SAVED) flash_border(dev, spr);
        else                 notice(dev, spr, screenshot_message(r));
    }
    return r;
}

const char* screenshot_message(int result)
{
    static char buf[40];
    switch (result) {
        case SHOT_SAVED:
            snprintf(buf, sizeof(buf), "Screenshot: %s", s_name);
            return buf;
        case SHOT_NO_SOURCE: return "Screenshot not available here";
        case SHOT_NO_SD:     return "Screenshot: no SD card";
        case SHOT_FAILED:    return "Screenshot failed";
        default:             return "";
    }
}
