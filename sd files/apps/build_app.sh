#!/usr/bin/env bash
# Build a native MeowKit ELF app from <dir>/app_main.c -> <dir>/app.elf
# (or [out.elf]), with the PlatformIO xtensa-esp32s3 toolchain.
#
# Usage:  sd\ files/apps/build_app.sh <app-dir> [out.elf]
# Example: "sd files/apps/build_app.sh" "sd files/apps/rogueradar"
#
# Toolchain, first one found:
#  1. $XTENSA_BIN (directory containing xtensa-esp32s3-elf-gcc)
#  2. ${PLATFORMIO_CORE_DIR:-~/.platformio}/packages/toolchain-xtensa-esp32s3/bin
#     (Linux or macOS; any `pio run -e esp32s3box` installs it)
#  3. `docker` from PATH (override with $DOCKER) and the meowkit-pio:local image
#
# The build is reproducible: toolchain 8.4.0+2021r2-patch5 (espressif32@6.0.1)
# gives a byte-identical app.elf on every host, which CI relies on
# (tools/app_signing/check_apps.sh).
#
# Loader requirements (see lib/elf_loader, meowkit-elf-loader memory):
#  - PIC shared object, entry = app_main
#  - post-strip the sections the loader neither needs nor tolerates
set -euo pipefail
DIR="${1:?usage: build_app.sh <app-dir> [out.elf]}"
DIR="$(cd "$DIR" && pwd)"
[ -f "$DIR/app_main.c" ] || { echo "no app_main.c in $DIR" >&2; exit 1; }
OUT="${2:-$DIR/app.elf}"
OUT="$(cd "$(dirname "$OUT")" && pwd)/$(basename "$OUT")"

# The native-app ABI header (mk_app_abi.h) lives with the firmware.
HERE="$(cd "$(dirname "$0")" && pwd)"
SDK="$(cd "$HERE/../../src/system" && pwd)"

BIN="${XTENSA_BIN:-${PLATFORMIO_CORE_DIR:-$HOME/.platformio}/packages/toolchain-xtensa-esp32s3/bin}"
if [ ! -x "$BIN/xtensa-esp32s3-elf-gcc" ]; then
  if [ -n "${XTENSA_BIN:-}" ]; then
    echo "no xtensa-esp32s3-elf-gcc in XTENSA_BIN=$XTENSA_BIN" >&2; exit 1
  fi
  # No local toolchain: run this same script inside the meowkit-pio image.
  DOCKER="${DOCKER:-docker}"
  command -v "$DOCKER" >/dev/null || {
    echo "no xtensa toolchain in $BIN and no docker in PATH;" \
         "run 'pio run -e esp32s3box' once or set XTENSA_BIN" >&2; exit 1; }
  "$DOCKER" run --rm -v meowkit-pio:/root/.platformio \
    -v "$HERE":/apps:ro -v "$SDK":/src/system:ro -v "$DIR":/app:ro \
    -v "$(dirname "$OUT")":/out \
    -e XTENSA_BIN=/root/.platformio/packages/toolchain-xtensa-esp32s3/bin \
    --entrypoint bash meowkit-pio:local \
    /apps/build_app.sh /app "/out/$(basename "$OUT")"
  exit
fi

# -O0 + -fno-merge-constants: the elf_loader section loader captures .rodata
# by name only and does not handle SHF_MERGE|SHF_STRINGS merged-string
# rodata (ES=1), which -O1+ produces and which faults at run time. -O0 also
# avoids jump tables (they need extra relocation the loader lacks). This is
# the proven-working recipe. See meowkit-elf-loader memory / tools README.
"$BIN/xtensa-esp32s3-elf-gcc" -mlongcalls -nostartfiles -nostdlib -fPIC -shared -e app_main \
     -fdata-sections -ffunction-sections -Wl,--gc-sections \
     -fvisibility=hidden -O0 -fno-merge-constants -I"$SDK" \
     -o "$OUT" "$DIR/app_main.c"
"$BIN/xtensa-esp32s3-elf-strip" --strip-unneeded \
  --remove-section=.comment --remove-section=.got.loc \
  --remove-section=.dynamic --remove-section=.xt.lit \
  --remove-section=.xt.prop --remove-section=.xtensa.info \
  "$OUT"
echo "built $OUT ($(wc -c < "$OUT" | tr -d ' ') bytes)"
