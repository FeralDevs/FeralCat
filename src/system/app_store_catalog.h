/**
 * @file  app_store_catalog.h
 * @brief App Store catalog model, strict parser and validators.
 *
 * Pure C++ (no Arduino/SD/WiFi), so it builds on the host for unit tests
 * (test/app_store). app_store.cpp only calls this AFTER the catalog bytes have
 * passed the Ed25519 release-key check, but the parser still treats its input
 * as hostile: every string is bounded, every app entry is validated, and an
 * entry that fails validation is skipped instead of being half-used.
 *
 * Catalog format (schema 2), one object per app inside "apps":
 *
 *   { "schema": 2, "seq": 3, "apps": [ {
 *       "id": "wifianalyzer",                 [a-z0-9_-]{1,31}, the /apps/<id> dir
 *       "name": "...", "author": "...", "icon": "...", "description": "...",
 *       "version": "1.0.0",
 *       "min_fw": "0.11.2",                   oldest firmware that can run it
 *       "size": 4780, "sha256": "<64 hex>",   app.elf
 *       "manifest_size": 99, "manifest_sha256": "<64 hex>",
 *       "files": { "elf": "apps/<id>/app.elf", "sig": "apps/<id>/app.elf.sig",
 *                  "manifest": "apps/<id>/manifest.ini" } } ] }
 *
 * "seq" is a publish counter: the device remembers the highest one it has
 * verified and refuses an older catalog (replay of a stale signed catalog).
 */
#pragma once
#include <stddef.h>
#include <stdint.h>

#define AS_CATALOG_SCHEMA    2
#define AS_MAX_APPS          16
#define AS_CATALOG_MAX_BYTES 16384        /* signed catalog.json size limit   */
#define AS_ELF_MAX_BYTES     (512u * 1024u)
#define AS_MANIFEST_MAX_BYTES 4096u
#define AS_SIG_BYTES         64

enum { AS_NEW = 0, AS_INSTALLED, AS_UPDATE, AS_NEWER };

struct StoreApp {
    char id[32], name[48], author[40], version[16], icon[24], min_fw[16];
    char elf[64], sig[64], manifest[64];   /* validated relative paths       */
    uint32_t elf_size, man_size;
    uint8_t  elf_sha256[32], man_sha256[32];
    int  state;                            /* AS_NEW / AS_INSTALLED / ...     */
    bool fw_ok;                            /* running firmware >= min_fw      */
};

enum AsCatalogError {
    AS_CAT_OK = 0,
    AS_CAT_MALFORMED,       /* not valid JSON / wrong top-level shape          */
    AS_CAT_SCHEMA,          /* "schema" missing or not AS_CATALOG_SCHEMA        */
    AS_CAT_NO_SEQ,          /* "seq" missing or not a positive integer          */
};

struct AsCatalogInfo {
    uint32_t seq;
    int entries;            /* app objects seen in "apps"                      */
    int invalid;            /* entries skipped by validation                   */
    int overflow;           /* valid entries dropped beyond AS_MAX_APPS        */
};

/* Parse a catalog. Valid apps are written to out[0..max) and their count is
 * returned via *count. Never reads past json[len]; json need not be
 * NUL-terminated. */
AsCatalogError as_catalog_parse(const char* json, size_t len,
                                StoreApp* out, int max, int* count,
                                AsCatalogInfo* info);

/* id: 1..31 chars of [a-z0-9_-]. Safe to use as a single path component. */
bool as_valid_id(const char* id);

/* Relative URL path from the catalog: [A-Za-z0-9._/-], no leading '/', no
 * empty or "."/".." segments. */
bool as_valid_path(const char* path);

/* "1.2.3" or "v1.2.3" (an optional "-suffix" is ignored). Returns false when
 * the string is not a version. */
bool as_parse_version(const char* s, uint32_t out[3]);

/* Compare two versions: <0, 0, >0. *ok is false (and 0 is returned) if either
 * side does not parse. */
int as_version_cmp(const char* a, const char* b, bool* ok);
