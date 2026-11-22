/* Host test for the streaming firmware verifier (meow_fw_verify_*).
 * Signs with a throwaway key; checks the streaming result always agrees with
 * one-shot crypto_ed25519_check and rejects every kind of tampering.
 * Run: test/fw_sign/run.sh */
#include "app_sign.h"
#include "monocypher.h"
#include "monocypher-ed25519.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

uint8_t meow_sign_test_pubkey[32];

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

static bool stream_verify(const std::vector<uint8_t>& img, const uint8_t sig[64], size_t chunk)
{
    meow_fw_verify_ctx ctx;
    meow_fw_verify_begin(&ctx, sig);
    for (size_t off = 0; off < img.size(); off += chunk) {
        size_t n = img.size() - off < chunk ? img.size() - off : chunk;
        meow_fw_verify_update(&ctx, img.data() + off, n);
    }
    return meow_fw_verify_final(&ctx);
}

static void sign(uint8_t sig[64], const uint8_t sk[64], const std::vector<uint8_t>& m)
{
    crypto_ed25519_sign(sig, sk, m.data(), m.size());
}

int main()
{
    uint8_t seed[32], sk[64];
    for (int i = 0; i < 32; i++) seed[i] = (uint8_t)(i * 7 + 1);
    crypto_ed25519_key_pair(sk, meow_sign_test_pubkey, seed);

    uint8_t other_seed[32], other_sk[64], other_pk[32];
    for (int i = 0; i < 32; i++) other_seed[i] = (uint8_t)(0xA5 ^ i);
    crypto_ed25519_key_pair(other_sk, other_pk, other_seed);

    srand(1234);
    const size_t sizes[]  = { 0, 1, 127, 128, 129, 4096, 3 * 4096 + 17, 1 << 20 };
    const size_t chunks[] = { 1, 7, 128, 4096, 1 << 20 };

    for (size_t sz : sizes) {
        std::vector<uint8_t> img(sz);
        for (auto& b : img) b = (uint8_t)rand();
        if (sz) img[0] = 0xE9;   /* ESP image magic, like a real firmware.bin */

        uint8_t sig[64];
        sign(sig, sk, img);
        static const uint8_t empty = 0;   /* meow_app_verify rejects NULL data */
        CHECK(meow_app_verify(sz ? img.data() : &empty, img.size(), sig));

        for (size_t c : chunks) {
            if (c == 1 && sz > 4096 * 4) continue;   /* keep runtime short */
            CHECK(stream_verify(img, sig, c));
        }

        /* Tampered signature: R half and S half. */
        uint8_t bad[64];
        memcpy(bad, sig, 64); bad[3]  ^= 0x01; CHECK(!stream_verify(img, bad, 4096));
        memcpy(bad, sig, 64); bad[40] ^= 0x80; CHECK(!stream_verify(img, bad, 4096));

        /* Signature by a different key. */
        uint8_t foreign[64];
        sign(foreign, other_sk, img);
        CHECK(!stream_verify(img, foreign, 4096));

        if (sz) {
            /* Flipped byte at the start, middle, end. */
            for (size_t pos : { (size_t)0, sz / 2, sz - 1 }) {
                std::vector<uint8_t> t = img; t[pos] ^= 0x10;
                CHECK(!stream_verify(t, sig, 4096));
                CHECK(stream_verify(t, sig, 4096) == meow_app_verify(t.data(), t.size(), sig));
            }
            /* Truncated image. */
            std::vector<uint8_t> t(img.begin(), img.end() - 1);
            CHECK(!stream_verify(t, sig, 4096));
        }
        /* Extended image (trailing garbage). */
        std::vector<uint8_t> ext = img; ext.push_back(0x00);
        CHECK(!stream_verify(ext, sig, 4096));
    }

    /* All-zero signature must not verify (small-order / degenerate input). */
    {
        std::vector<uint8_t> img(1000, 0xE9);
        uint8_t zero[64] = {0};
        CHECK(!stream_verify(img, zero, 4096));
    }

    if (failures) { printf("%d check(s) failed\n", failures); return 1; }
    printf("fw_sign: all checks passed\n");
    return 0;
}
