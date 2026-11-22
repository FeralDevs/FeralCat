#!/usr/bin/env bash
# Check every native ELF app under "sd files/apps": the committed app.elf
# must be exactly what build_app.sh makes from app_main.c, and app.elf.sig
# must verify against the release key the firmware trusts
# (APP_SIGN_PUBKEY in src/system/app_sign.cpp).
#
# Usage:  tools/app_signing/check_apps.sh
# Needs the xtensa toolchain (see build_app.sh) and a C compiler for meowsign.
# On failure the freshly built ELFs are left in $CHECK_APPS_OUT (default: a
# temp dir) so a stale app can be diffed or replaced.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
APPS="$ROOT/sd files/apps"
OUT="${CHECK_APPS_OUT:-$(mktemp -d)}"
mkdir -p "$OUT"

# The key the firmware actually trusts, not the reference copy.
PUB="$(sed -n '/APP_SIGN_PUBKEY\[32\]/,/};/p' "$ROOT/src/system/app_sign.cpp" \
       | grep -o '0x[0-9a-fA-F]\{2\}' | sed 's/0x//' | tr -d '\n' | tr 'A-F' 'a-f')"
[ "${#PUB}" -eq 64 ] || { echo "cannot read APP_SIGN_PUBKEY from app_sign.cpp" >&2; exit 1; }
REF="$(tr -d ' \r\n' < "$ROOT/tools/app_signing/app_signing.pub")"
[ "$PUB" = "$REF" ] || {
  echo "FAIL app_signing.pub ($REF) != APP_SIGN_PUBKEY in app_sign.cpp ($PUB)" >&2; exit 1; }

MC="$ROOT/lib/monocypher/src"
MEOWSIGN="$OUT/meowsign"
cc -O2 -std=c99 -I"$MC" "$ROOT/tools/app_signing/meowsign.c" \
   "$MC/monocypher.c" "$MC/monocypher-ed25519.c" -o "$MEOWSIGN"

fail=0 n=0
for dir in "$APPS"/*/; do
  dir="${dir%/}"; name="$(basename "$dir")"
  [ -f "$dir/app_main.c" ] || [ -f "$dir/app.elf" ] || continue   # Lua app
  n=$((n + 1))
  if [ ! -f "$dir/app_main.c" ]; then
    echo "FAIL $name: app.elf without app_main.c"; fail=1; continue
  fi
  if [ ! -f "$dir/app.elf" ]; then
    echo "FAIL $name: app_main.c without a committed app.elf"; fail=1; continue
  fi
  ok=1
  if ! "$APPS/build_app.sh" "$dir" "$OUT/$name.elf" >/dev/null; then
    echo "FAIL $name: app_main.c does not build"; ok=0
  elif ! cmp -s "$OUT/$name.elf" "$dir/app.elf"; then
    echo "FAIL $name: app.elf is stale; rebuild with build_app.sh and re-sign" \
         "(fresh build: $OUT/$name.elf)"
    ok=0
  fi
  if [ ! -f "$dir/app.elf.sig" ]; then
    echo "FAIL $name: no app.elf.sig"; ok=0
  elif ! "$MEOWSIGN" verify "$PUB" "$dir/app.elf" "$dir/app.elf.sig" >/dev/null 2>&1; then
    echo "FAIL $name: app.elf.sig does not verify against the release key"; ok=0
  fi
  if [ "$ok" -eq 1 ]; then
    echo "ok   $name ($(wc -c < "$dir/app.elf" | tr -d ' ') bytes, reproducible, signature valid)"
  else
    fail=1
  fi
done
[ "$n" -gt 0 ] || { echo "no ELF apps found in $APPS" >&2; exit 1; }
[ "$fail" -eq 0 ] || { echo "ELF app check failed (fresh builds in $OUT)"; exit 1; }
echo "all $n ELF apps OK"
