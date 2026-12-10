#!/usr/bin/env bash
set -euo pipefail
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
toolchain=$(bash "$repo/scripts/toolchain.sh")
winrt_include=$(bash "$repo/scripts/winrt.sh")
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
python3 "$repo/scripts/package-taskbar.py"
"$toolchain/bin/x86_64-w64-mingw32-clang++" -std=c++20 -Os -Wall -Wextra -Werror \
    -Wno-unknown-pragmas -DUNICODE -D_UNICODE -DWINVER=0x0A00 \
    -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000008 \
    -I "$build" -I "$repo/taskbar" -idirafter "$winrt_include" \
    "$build/taskbar-host.cpp" "$repo/taskbar/symbols.cpp" \
    -shared -static -Wl,--gc-sections -Wl,--no-insert-timestamp -s \
    -lole32 -loleaut32 -lruntimeobject -lversion -ldbghelp -luuid \
    -o "$output/MemoryMonitorTaskbar.dll"
"$toolchain/bin/x86_64-w64-mingw32-clang" -std=c17 -Os -Wall -Wextra -Werror \
    -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -I "$build" -I "$repo/core" \
    -I "$repo/windows" \
    "$repo/windows/main.c" "$repo/windows/taskbar-host.c" \
    "$repo/windows/taskbar-injector.c" "$repo/windows/diagnostics.c" \
    "$repo/core/metrics.c" "$build/resource.o" \
    -municode -mwindows -static -Wl,--gc-sections -Wl,--no-insert-timestamp -s \
    -luser32 -lgdi32 -lshell32 -ladvapi32 -lole32 -o "$output/MemoryMonitor.exe"
mkdir -p "$output/scripts" "$output/wsl" "$output/assets/icons" "$output/licenses"
cp -- "$repo/scripts/start.sh" "$repo/scripts/autostart.sh" "$repo/scripts/launch.ps1" \
    "$repo/scripts/measure.ps1" "$repo/scripts/measure-injected.ps1" "$output/scripts/"
cp -- "$repo/wsl/collector.sh" "$repo/wsl/collector-lib.sh" "$output/wsl/"
cp -- "$repo/VERSION" "$repo/README.md" "$output/"
cp -- "$repo/assets/icons/README.md" "$repo/assets/icons/brand-windows.svg" \
    "$repo/assets/icons/terminal.svg" \
    "$repo/assets/icons/LICENSE-Tabler" "$output/assets/icons/"
cp -- "$repo/taskbar/COPYING" "$output/licenses/GPL-3.0.txt"
"$toolchain/bin/x86_64-w64-mingw32-objdump" -p "$output/MemoryMonitor.exe" > "$build/pe-imports.txt"
"$toolchain/bin/x86_64-w64-mingw32-objdump" -p "$output/MemoryMonitorTaskbar.dll" > "$build/taskbar-pe-imports.txt"
if grep -Eiq 'DLL Name: (windhawk|libc\+\+|libunwind)' "$build/pe-imports.txt" "$build/taskbar-pe-imports.txt"; then
    printf '%s\n' 'Unexpected Windhawk or dynamic C++ runtime import' >&2
    exit 1
fi
sha256sum "$output/MemoryMonitor.exe" "$output/MemoryMonitorTaskbar.dll"
printf 'Built %s and %s\n' "$output/MemoryMonitor.exe" "$output/MemoryMonitorTaskbar.dll"
