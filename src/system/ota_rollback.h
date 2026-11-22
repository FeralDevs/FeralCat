/**
 * @file  ota_rollback.h
 * @brief Automatic rollback of a freshly flashed OTA image that fails to boot.
 *
 * After an OTA/SD update the bootloader marks the new slot PENDING_VERIFY on
 * its first boot. If the device resets again before the app confirms itself
 * (crash, hang + manual reset), the bootloader rolls back to the previous slot.
 * The Arduino core would confirm immediately in initArduino(); we defer that
 * (verifyRollbackLater) until the UI has been running for a few seconds.
 *
 * Images flashed over USB / the web installer are never PENDING_VERIFY, so
 * this only ever acts on OTA updates. Bootloaders built without rollback
 * support simply ignore it.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Mark the running image valid now (idempotent, cheap after the first call). */
void ota_rollback_confirm(void);

/* Call from loop(): confirms once the main loop has run for a few seconds. */
void ota_rollback_tick(void);

#ifdef __cplusplus
}
#endif
