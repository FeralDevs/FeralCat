/**
 * @file elf_runner.h
 * @brief Load and run a native ELF app from the SD card (spike).
 *
 * Wraps Espressif's elf_loader (lib/elf_loader): reads an .elf into RAM,
 * relocates it, calls its app_main, then frees everything. Internal-RAM exec
 * for now (small apps); PSRAM comes later. NOT sandboxed — see the wiki.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Run the ELF at `path` (SD_MMC path, e.g. "/apps/hello/app.elf").
 * On success returns the app's return code (>=0) and writes a short status into
 * `msg`. On failure returns a negative error and puts the reason in `msg`. */
int meow_elf_run_file(const char* path, int argc, char* argv[],
                      char* msg, size_t msg_len);

/* Boot-time crash check. If the NVS breadcrumb shows an app run that never
 * returned, append one line to /logs/crash.log (only when `sd_ok`), copy the app
 * dir into `app`, set *power_loss when the reset was a power cut rather than a
 * fault, and clear the breadcrumb. Returns 1 if an unfinished run was found. */
int meow_elf_crash_check(char* app, size_t app_len, int* power_loss, int sd_ok);

/* Drop the breadcrumb (no NVS write when none is set). Used on clean exits and
 * before a deliberate power-off so neither is reported as a crash. */
void meow_elf_breadcrumb_clear(void);

#ifdef __cplusplus
}
#endif
