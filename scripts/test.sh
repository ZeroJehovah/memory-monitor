#!/usr/bin/env bash
set -euo pipefail
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
mkdir -p "$repo/build"
cc=${CC:-gcc}
"$cc" -std=c17 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
    -fno-omit-frame-pointer -I "$repo/core" "$repo/tests/test_metrics.c" "$repo/core/metrics.c" \
    -o "$repo/build/test-metrics"
"$repo/build/test-metrics"
bash "$repo/tests/test_collector.sh"
for script in "$repo"/scripts/*.sh "$repo"/wsl/*.sh "$repo"/tests/*.sh; do bash -n "$script"; done
