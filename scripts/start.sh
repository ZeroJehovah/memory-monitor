#!/usr/bin/env bash
set -euo pipefail
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
release_dir=${1:?Usage: bash scripts/start.sh /mnt/DRIVE/path/to/MemoryMonitor}
release_dir=$(cd -- "$release_dir" && pwd)
[[ -x "$release_dir/MemoryMonitor.exe" ]] || { printf 'Build/copy MemoryMonitor.exe first.\n' >&2; exit 1; }
[[ -n ${WSL_DISTRO_NAME:-} ]] || { printf 'Run from an already running WSL distribution.\n' >&2; exit 1; }
mkdir -p -- "$release_dir/data"
windows_exe=$(wslpath -w "$release_dir/MemoryMonitor.exe")
windows_data=$(wslpath -w "$release_dir/data")
# Arguments are transported as UTF-8 base64, not interpolated into PowerShell code.
exe64=$(printf %s "$windows_exe" | base64 -w0)
data64=$(printf %s "$windows_data" | base64 -w0)
distro64=$(printf %s "$WSL_DISTRO_NAME" | base64 -w0)
powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass \
    -File "$(wslpath -w "$repo/scripts/launch.ps1")" "$exe64" "$data64" "$distro64"
# A systemd user unit, when installed, owns the sampler: restart it instead of
# starting a second collector that would only wait for the same lock.
unit=memory-monitor-collector.service
if command -v systemctl >/dev/null 2>&1 && systemctl --user is-enabled --quiet "$unit" 2>/dev/null; then
    if systemctl --user restart "$unit" 2>/dev/null; then
        printf 'Collector is managed by %s; restarted it.\n' "$unit"
        exit 0
    fi
fi
if ! flock -n "$release_dir/data/collector.lock" true; then
    printf 'Viewer started; a collector for this directory is already running.\n'
    exit 0
fi
setsid --fork bash "$repo/wsl/collector.sh" "$release_dir/data" \
    >> "$release_dir/data/collector.log" 2>&1 < /dev/null
sleep 1
collector_pid=
if ! read -r collector_pid < "$release_dir/data/collector.pid" || \
   [[ ! $collector_pid =~ ^[0-9]+$ ]] || ! kill -0 "$collector_pid" 2>/dev/null; then
    tail -n 12 "$release_dir/data/collector.log" >&2
    exit 1
fi
printf 'Collector started (PID %s); its lease ends when the window closes.\n' "$collector_pid"
