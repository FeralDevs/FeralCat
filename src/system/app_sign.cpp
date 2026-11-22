/**
 * @file app_sign.cpp
 * @brief See app_sign.h. Ed25519 verify via vendored Monocypher.
 */
#include "app_sign.h"
#include "monocypher.h"
#include "monocypher-ed25519.h"
#include <string.h>

#ifdef MEOW_SIGN_HOST_TEST
/* Host unit tests (test/fw_sign) only: they sign with a throwaway key, so the
 * key is supplied by the test instead of the release key below. */
#ifdef ARDUINO
#error "MEOW_SIGN_HOST_TEST must never be set in a firmware build"
#endif
extern uint8_t meow_sign_test_pubkey[32];
#define APP_SIGN_PUBKEY meow_sign_test_pubkey
#else
/* MeowKit app-signing public key (Ed25519).
 * Private seed lives off-device (see tools/app_signing/README). To rotate,
 * run `meowsign keygen` and paste the printed array here. */
static const uint8_t APP_SIGN_PUBKEY[32] = {
    0x0b, 0x13, 0x11, 0x66, 0x74, 0x71, 0x02, 0x52,
    0x68, 0xda, 0x14, 0x77, 0x0a, 0x39, 0xd1, 0xb9,
    0x3c, 0xc9, 0x30, 0xbe, 0x50, 0xb0, 0x33, 0x3d,
    0xae, 0xc5, 0x0a, 0x05, 0x01, 0x1f, 0xe9, 0x7e
};
#endif

bool meow_app_verify(const uint8_t* data, size_t len, const uint8_t* sig64)
{
    if (!data || !sig64) return false;
    /* crypto_ed25519_check returns 0 on a valid signature, -1 otherwise. */
    return crypto_ed25519_check(sig64, APP_SIGN_PUBKEY, data, len) == 0;
}

void meow_fw_verify_begin(meow_fw_verify_ctx* ctx, const uint8_t* sig64)
{
    memcpy(ctx->sig, sig64, 64);
    crypto_sha512_init(&ctx->sha);
    crypto_sha512_update(&ctx->sha, ctx->sig, 32);          /* R */
    crypto_sha512_update(&ctx->sha, APP_SIGN_PUBKEY, 32);   /* A */
}

void meow_fw_verify_update(meow_fw_verify_ctx* ctx, const uint8_t* data, size_t len)
{
    crypto_sha512_update(&ctx->sha, data, len);             /* M */
}

bool meow_fw_verify_final(meow_fw_verify_ctx* ctx)
{
    uint8_t hash[64], h_ram[32];
    crypto_sha512_final(&ctx->sha, hash);
    crypto_eddsa_reduce(h_ram, hash);
    bool ok = crypto_eddsa_check_equation(ctx->sig, APP_SIGN_PUBKEY, h_ram) == 0;
    crypto_wipe(hash, sizeof(hash));
    crypto_wipe(ctx, sizeof(*ctx));
    return ok;
}
