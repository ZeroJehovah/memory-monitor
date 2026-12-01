#!/usr/bin/env bash
set -euo pipefail
release=20261117
archive="llvm-mingw-${release}-ucrt-ubuntu-22.04-x86_64.tar.xz"
checksum=e7a15a49a2ea95e9f3d8a9d0cfabe5052a4b10fb4777cc54de5a8c27b64bb701
cache="${MEMORY_MONITOR_TOOLCHAIN_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/memory-monitor}"
prefix="$cache/${archive%.tar.xz}"
if [[ ! -x "$prefix/bin/x86_64-w64-mingw32-clang" ]]; then
    mkdir -p "$cache"
    curl --fail --location --retry 3 -o "$cache/$archive.part" \
        "https://github.com/mstorsjo/llvm-mingw/releases/download/$release/$archive"
    printf '%s  %s\n' "$checksum" "$cache/$archive.part" | sha256sum --check >&2
    mv -- "$cache/$archive.part" "$cache/$archive"
    tar -xJf "$cache/$archive" -C "$cache"
fi
printf '%s\n' "$prefix"
