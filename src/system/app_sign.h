/**
 * @file app_sign.h
 * @brief Ed25519 signature verification for native ELF apps.
 *
 * Apps are signed offline with tools/app_signing/meowsign (same Monocypher
 * source, so signatures are byte-compatible). The signing seed is kept off the
 * device; only the 32-byte public key is baked into the firmware.
 *
 * A signed app carries a detached 64-byte signature file "<app>.sig" next to
 * it. The loader (elf_runner) verifies it before running; unsigned or
 * bad-signature apps run only when the user has enabled "Allow unsigned apps"
 * in Settings ▸ Features.
 *
 * Firmware images (firmware.bin) are signed with the same release key. They
 * are too large to hold in RAM, so they are verified incrementally while they
 * stream into the OTA slot: meow_fw_verify_begin / _update / _final.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "monocypher-ed25519.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Verify a detached Ed25519 signature (64 bytes) over `data` (`len` bytes)
 * against the firmware's built-in public key. Returns true iff valid. */
bool meow_app_verify(const uint8_t* data, size_t len, const uint8_t* sig64);

/* Streaming verify of a detached Ed25519 signature over a large image.
 * Ed25519 hashes SHA-512(R || A || M), where R is the first half of the
 * signature, so with the signature known up front the hash can run over the
 * image as it is written. Feed exactly the bytes that go to flash, in order;
 * _final is then equivalent to meow_app_verify over the whole image. */
typedef struct {
    crypto_sha512_ctx sha;
    uint8_t           sig[64];
} meow_fw_verify_ctx;

void meow_fw_verify_begin (meow_fw_verify_ctx* ctx, const uint8_t* sig64);
void meow_fw_verify_update(meow_fw_verify_ctx* ctx, const uint8_t* data, size_t len);
bool meow_fw_verify_final (meow_fw_verify_ctx* ctx);   /* wipes ctx */

#ifdef __cplusplus
}
#endif
