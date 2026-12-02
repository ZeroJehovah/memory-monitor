#!/usr/bin/env bash
set -euo pipefail
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
toolchain=$(bash "$repo/scripts/toolchain.sh")
build="$repo/build"
output="$repo/dist/MemoryMonitor"
mkdir -p "$build" "$output"
find "$output" -mindepth 1 -delete
read -r version < "$repo/VERSION"
[[ $version =~ ^([0-9]+)\.([0-9]+)\.([0-9]+)$ ]] || exit 1
printf '#define MM_VERSION "%s"\n#define MM_VERSION_NUM %s,%s,%s,0\n' \
    "$version" "${BASH_REMATCH[1]}" "${BASH_REMATCH[2]}" "${BASH_REMATCH[3]}" > "$build/version.h"
"$toolchain/bin/x86_64-w64-mingw32-windres" -I "$build" -I "$repo/windows" -I "$repo/assets/icons" \
    "$repo/windows/app.rc" -O coff -o "$build/resource.o"
"$toolchain/bin/x86_64-w64-mingw32-clang" -std=c17 -Os -Wall -Wextra -Werror \
    -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -I "$build" -I "$repo/core" \
    "$repo/windows/main.c" "$repo/windows/taskbar-overlay.c" "$repo/windows/diagnostics.c" \
    "$repo/core/metrics.c" "$build/resource.o" \
    -municode -mwindows -static -Wl,--gc-sections -Wl,--no-insert-timestamp -s \
    -luser32 -lgdi32 -lshell32 -ladvapi32 -lole32 -o "$output/MemoryMonitor.exe"
mkdir -p "$output/scripts" "$output/wsl" "$output/assets/icons"
cp -- "$repo/scripts/start.sh" "$repo/scripts/launch.ps1" "$repo/scripts/measure.ps1" "$output/scripts/"
cp -- "$repo/wsl/collector.sh" "$repo/wsl/collector-lib.sh" "$output/wsl/"
cp -- "$repo/VERSION" "$repo/README.md" "$output/"
cp -a -- "$repo/assets/icons/." "$output/assets/icons/"
"$toolchain/bin/x86_64-w64-mingw32-objdump" -p "$output/MemoryMonitor.exe" > "$build/pe-imports.txt"
sha256sum "$output/MemoryMonitor.exe"
printf 'Built %s\n' "$output/MemoryMonitor.exe"
