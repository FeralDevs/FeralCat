/**
 * @file  ota_rollback.cpp
 * @brief See ota_rollback.h.
 */
#include "ota_rollback.h"
#include <Arduino.h>
#include "esp_ota_ops.h"

/* How long loop() must keep running before the new image counts as good. */
#define OTA_CONFIRM_AFTER_MS 5000

static bool     s_done = false;
static uint32_t s_loop_start = 0;

/* Overrides the core's weak hook: keep the image PENDING_VERIFY past
 * initArduino() so a crash during boot still rolls back. */
extern "C" bool verifyRollbackLater() { return true; }

extern "C" void ota_rollback_confirm(void)
{
    if (s_done) return;
    s_done = true;

    const esp_partition_t* running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (running && esp_ota_get_state_partition(running, &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
        printf("[OTA] new image confirmed (%s)\n", esp_err_to_name(err));
    }
}

extern "C" void ota_rollback_tick(void)
{
    if (s_done) return;
    uint32_t now = millis();
    if (!s_loop_start) { s_loop_start = now ? now : 1; return; }
    if (now - s_loop_start >= OTA_CONFIRM_AFTER_MS) ota_rollback_confirm();
}
