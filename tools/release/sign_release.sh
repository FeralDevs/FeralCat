#!/usr/bin/env bash
# Sign the release firmware images with the FeralCat release key (Ed25519),
# verify the result against the public key in the repo, refresh SHA256SUMS.txt.
#
#   tools/release/sign_release.sh <tag> [seed]
#
# seed defaults to $MEOW_SIGN_SEED. It is THE release key: run this offline on
# the maintainer's machine only — never in CI, never commit the seed.
#
# Produces, in releases/:
#   firmware.bin.sig                  ← checked on-device by Update over WiFi / from SD
#   feralcat-OTA-merged-0x0.bin.sig   ← checked by the Installer's update workflow
# Upload both .sig files to the GitHub release next to the images.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
TAG="${1:?usage: sign_release.sh <tag> [seed]}"
SEED="${2:-${MEOW_SIGN_SEED:-}}"
[ -n "$SEED" ] || { echo "error: pass the seed path or set MEOW_SIGN_SEED" >&2; exit 1; }
[ -f "$SEED" ] || { echo "error: seed not found: $SEED" >&2; exit 1; }

REL="$ROOT/releases"
MS="$ROOT/tools/app_signing/meowsign"
PUB="$(tr -d '[:space:]' < "$ROOT/tools/app_signing/app_signing.pub")"

# The images must be the build of this tag.
VER="$(sed -n 's/^#define MEOWGOTCHI_FW_VERSION *"\(.*\)".*/\1/p' "$ROOT/src/bsp/config.h")"
[ "$VER" = "$TAG" ] || { echo "error: config.h says $VER, not $TAG" >&2; exit 1; }

[ -x "$MS" ] || "$ROOT/tools/app_signing/build.sh" >/dev/null

# The seed must be the release key, not some other key.
"$MS" pub "$SEED" | grep -qi "$PUB" || { echo "error: seed does not match app_signing.pub" >&2; exit 1; }

for img in firmware.bin feralcat-OTA-merged-0x0.bin; do
    [ -f "$REL/$img" ] || { echo "error: missing releases/$img" >&2; exit 1; }
    # firmware.bin must be an ESP app image (magic 0xE9) — never sign anything else.
    [ "$(head -c1 "$REL/$img" | od -An -tx1 | tr -d ' ')" = "e9" ] \
        || { echo "error: releases/$img is not an ESP image" >&2; exit 1; }
    "$MS" sign "$SEED" "$REL/$img" "$REL/$img.sig"
    "$MS" verify "$PUB" "$REL/$img" "$REL/$img.sig" >/dev/null \
        || { echo "error: verification of $img.sig failed" >&2; exit 1; }
    echo "signed + verified: releases/$img.sig"
done

# Refresh the checksums (images, signatures, this tag's app bundle if present).
cd "$REL"
files=(firmware.bin firmware.bin.sig feralcat-OTA-merged-0x0.bin feralcat-OTA-merged-0x0.bin.sig)
[ -f "feralcat-apps-$TAG.zip" ] && files+=("feralcat-apps-$TAG.zip")
if command -v sha256sum >/dev/null; then sha256sum "${files[@]}"; else shasum -a 256 "${files[@]}"; fi > SHA256SUMS.txt
echo "updated: releases/SHA256SUMS.txt"
