#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
NDK="${ANDROID_NDK_HOME:-${ANDROID_NDK_ROOT:-}}"
if [[ -z "$NDK" || ! -d "$NDK" ]]; then
  echo "ERROR: Set ANDROID_NDK_HOME to Android NDK r27c (27.2.12479018)." >&2
  exit 2
fi
API="${API:-24}"
# Keep instruction selection at the ARMv8-A + NEON baseline while using
# generic scheduling by default. A device-specific tune may be supplied only
# after measuring it on the intended phone.
CPU_TUNE="${CALVIN_CPU_TUNE:-generic}"
OUT="${OUT_DIR:-$ROOT/out-android}"
mkdir -p "$OUT"
TOOLBIN="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
CLANG="$TOOLBIN/aarch64-linux-android${API}-clang++"
# The NDK target wrapper delegates to the generic clang++ driver. Some cached
# or repackaged NDK trees can lose the clang++ symlink; restore the standard
# alias when the real clang executable is present.
if [[ ! -x "$TOOLBIN/clang++" && -x "$TOOLBIN/clang" ]]; then
  rm -f "$TOOLBIN/clang++"
  ln -s clang "$TOOLBIN/clang++"
fi
if [[ ! -x "$TOOLBIN/clang" || ! -x "$TOOLBIN/clang++" || ! -x "$CLANG" ]]; then
  echo "ERROR: Incomplete Android NDK compiler toolchain." >&2
  echo "Expected executable clang, clang++, and target wrapper: $CLANG" >&2
  echo "NDK: $NDK" >&2
  ls -la "$TOOLBIN"/clang* 2>/dev/null || true
  exit 2
fi
"$CLANG" --version >/dev/null

# Accept either the flat native-folder copy or the original Java resource path.
NET="${CALVIN_NET_FILE:-}"
if [[ -z "$NET" ]]; then
  if [[ -f "$ROOT/calvin1024_16b_hobbes_data.nnue" ]]; then
    NET="$ROOT/calvin1024_16b_hobbes_data.nnue"
  elif [[ -f "$ROOT/../src/main/resources/calvin1024_16b_hobbes_data.nnue" ]]; then
    NET="$ROOT/../src/main/resources/calvin1024_16b_hobbes_data.nnue"
  fi
fi
if [[ -z "$NET" || ! -f "$NET" ]]; then
  echo "ERROR: Missing original Calvin network calvin1024_16b_hobbes_data.nnue." >&2
  echo "Place it in calvin/ or src/main/resources/, or set CALVIN_NET_FILE." >&2
  echo "This uploaded ZIP does not contain the NNUE file." >&2
  exit 2
fi
NET_SIZE="$(stat -c '%s' "$NET")"
NET_SHA="$(sha256sum "$NET" | awk '{print $1}')"
PAYLOAD_SIZE=$(( (16 * 768 * 1024 + 1024 + 2 * 1024 + 1) * 2 ))
PADDED_SIZE=$(( (PAYLOAD_SIZE + 63) / 64 * 64 ))
if [[ "$NET_SIZE" != "$PAYLOAD_SIZE" && "$NET_SIZE" != "$PADDED_SIZE" ]]; then
  echo "ERROR: Calvin 16-bucket NNUE has the wrong byte length." >&2
  echo "Expected payload: ${PAYLOAD_SIZE}; or 64-byte padded: ${PADDED_SIZE}" >&2
  echo "Actual: ${NET_SIZE}; SHA-256: ${NET_SHA}" >&2
  exit 2
fi
if [[ -n "${CALVIN_EXPECTED_NET_SHA256:-}" && "$NET_SHA" != "$CALVIN_EXPECTED_NET_SHA256" ]]; then
  echo "ERROR: NNUE SHA-256 does not match CALVIN_EXPECTED_NET_SHA256." >&2
  echo "Expected: ${CALVIN_EXPECTED_NET_SHA256}" >&2
  echo "Actual:   ${NET_SHA}" >&2
  exit 2
fi
echo "Using Calvin 16-bucket NNUE: ${NET_SIZE} bytes, SHA-256 ${NET_SHA}"
EMBED="$OUT/calvin_embed.S"
sed "s|@CALVIN_NET_PATH@|$NET|g" "$ROOT/calvin_embed.S.in" > "$EMBED"
"$CLANG" -std=c++17 -O3 -DNDEBUG -fno-rtti \
  -march=armv8-a+simd "-mtune=${CPU_TUNE}" -static-libstdc++ \
  -Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384 \
  -DCALVIN_EMBEDDED_NET=1 "$ROOT/calvin.cpp" "$EMBED" -o "$OUT/calvin"
"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf" -h "$OUT/calvin" | grep -E 'Class:|Machine:|Type:'
"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-readelf" -l "$OUT/calvin" | grep -E 'LOAD|INTERP'
file "$OUT/calvin"
echo "Built: $OUT/calvin"
echo "NNUE is embedded; no sidecar network file is required at runtime."
