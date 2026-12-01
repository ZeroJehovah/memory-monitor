#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
source "$repo/wsl/collector-lib.sh"
test_dir=$(mktemp -d)
trap 'rm -rf -- "$test_dir"' EXIT
check() {
    printf '%s\n' "$1" > "$test_dir/meminfo"
    mm_read_meminfo "$test_dir/meminfo"
    [[ $MM_TOTAL_BYTES == "$2" && $MM_AVAILABLE_BYTES == "$3" ]]
}
reject() {
    printf '%s\n' "$1" > "$test_dir/meminfo"
    if mm_read_meminfo "$test_dir/meminfo"; then printf 'Invalid input accepted\n' >&2; exit 1; fi
}
check $'MemAvailable:\t6291456 kB\nMemTotal: 8388608 kB' 8589934592 6442450944
check $'MemTotal: 0001 kB\nMemAvailable: 0 kB' 1024 0
check $'MemTotal: 1 kB\nMemAvailable: 1 kB' 1024 1024
check $'MemTotal: 18014398509481983 kB\nMemAvailable: 0 kB' 18446744073709550592 0
reject $'MemTotal: 0 kB\nMemAvailable: 0 kB'
reject $'MemTotal: 1 kB\nMemAvailable: 2 kB'
reject $'MemTotal: 1 MB\nMemAvailable: 0 kB'
reject $'MemTotal: -1 kB\nMemAvailable: 0 kB'
reject $'MemTotal: 1 kB'
reject $'MemTotal: 18014398509481984 kB\nMemAvailable: 0 kB'
reject $'MemTotal: 1 kB\nMemAvailable: 0 kB\nMemAvailable: 0 kB'
reject $'MemTotal: 1 kB garbage\nMemAvailable: 0 kB'
printf 'collector: field, unit, range and unsigned conversion tests passed\n'
