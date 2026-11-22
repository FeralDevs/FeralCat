#!/usr/bin/env bash
# Build + run the firmware-signature host test. Needs a C/C++ compiler
# (e.g. `docker run --rm -v "$PWD":/w -w /w gcc:13 test/fw_sign/run.sh`).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
MC="$ROOT/lib/monocypher/src"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
cc  -O2 -std=c99 -Wall -Wextra -Werror -I"$MC" -c "$MC/monocypher.c"         -o "$OUT/mc.o"
cc  -O2 -std=c99 -Wall -Wextra -Werror -I"$MC" -c "$MC/monocypher-ed25519.c" -o "$OUT/mc25519.o"
c++ -O2 -std=c++17 -Wall -Wextra -Werror -DMEOW_SIGN_HOST_TEST \
    -I"$MC" -I"$ROOT/src/system" \
    "$ROOT/test/fw_sign/fw_sign_test.cpp" "$ROOT/src/system/app_sign.cpp" \
    "$OUT/mc.o" "$OUT/mc25519.o" -o "$OUT/fw_sign_test"
"$OUT/fw_sign_test"
