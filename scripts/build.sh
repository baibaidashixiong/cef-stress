#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DIST="$ROOT/dist"
CEF_RUNTIME="${CEF_RUNTIME:-/home/zqz/opt/cef/dingding/DingDing/main/current/plugins/dtwebview}"
CC="${CC:-i686-w64-mingw32-gcc}"

if ! command -v "$CC" >/dev/null 2>&1; then
  echo "32-bit MinGW compiler not found: $CC" >&2
  exit 1
fi
if [[ ! -f "$CEF_RUNTIME/libcef.dll" ]]; then
  echo "CEF runtime not found: $CEF_RUNTIME/libcef.dll" >&2
  exit 1
fi

mkdir -p "$DIST/locales"

"$CC" \
  -std=c11 \
  -O2 \
  -Wall \
  -Wextra \
  -Wno-cast-function-type \
  -D_WIN32_WINNT=0x0601 \
  -DUNICODE \
  -D_UNICODE \
  -I"$ROOT/third_party/cef" \
  "$ROOT/src/main.c" \
  -o "$DIST/cef-renderer-stress.exe" \
  -lshell32 \
  -luser32 \
  -lgdi32

cp -f "$ROOT/crash_reporter.cfg" "$DIST/crash_reporter.cfg"
cp -a "$ROOT/web" "$DIST/"

runtime_files=(
  libcef.dll
  chrome_elf.dll
  chrome_100_percent.pak
  chrome_200_percent.pak
  resources.pak
  icudtl.dat
  snapshot_blob.bin
  v8_context_snapshot.bin
  libEGL.dll
  libGLESv2.dll
  d3dcompiler_47.dll
  vk_swiftshader.dll
  vk_swiftshader_icd.json
  vulkan-1.dll
)

for file in "${runtime_files[@]}"; do
  if [[ -f "$CEF_RUNTIME/$file" ]]; then
    cp -f "$CEF_RUNTIME/$file" "$DIST/$file"
  fi
done

for locale in en-US.pak zh-CN.pak en-US.pak.info zh-CN.pak.info; do
  if [[ -f "$CEF_RUNTIME/locales/$locale" ]]; then
    cp -f "$CEF_RUNTIME/locales/$locale" "$DIST/locales/$locale"
  fi
done

file "$DIST/cef-renderer-stress.exe"
du -sh "$DIST"
echo "Built: $DIST/cef-renderer-stress.exe"
