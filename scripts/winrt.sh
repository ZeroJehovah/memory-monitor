#!/usr/bin/env bash
set -euo pipefail
cache="${MEMORY_MONITOR_TOOLCHAIN_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/memory-monitor}"
include=${MEMORY_MONITOR_WINRT_INCLUDE:-$cache/cppwinrt/include}
if [[ ! -f "$include/winrt/Windows.UI.Xaml.h" ]]; then
    printf '%s\n' \
        'C++/WinRT projection headers are required for the injected taskbar DLL.' \
        "Set MEMORY_MONITOR_WINRT_INCLUDE to a directory containing winrt/Windows.UI.Xaml.h," \
        "or install them at $cache/cppwinrt/include." >&2
    exit 1
fi
printf '%s\n' "$include"
