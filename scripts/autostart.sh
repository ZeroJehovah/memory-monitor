#!/usr/bin/env bash
# Optional WSL-internal autostart: start the WSL collector for an existing
# Windows viewer. Intended to run from inside WSL (for example a user crontab
# @reboot entry). It never starts a distribution, a Windows process, Explorer,
# or the taskbar component, and it exits quietly when there is nothing to do.
set -uo pipefail
export LC_ALL=C
if [[ $# -ne 1 ]]; then
    printf 'Usage: bash autostart.sh SHARED_DIRECTORY\n' >&2
    exit 2
fi
release_dir=$(cd -- "$1" && pwd) || exit 1
data_dir=$release_dir/data
collector=$release_dir/wsl/collector.sh
lease=$data_dir/viewer.lease
lock=$data_dir/collector.lock
# The viewer republishes its lease every few seconds; older than this means
# no viewer is running and nothing should be started.
max_age=${MEMORY_MONITOR_LEASE_MAX_AGE:-60}
state_dir=${MEMORY_MONITOR_STATE_DIR:-${XDG_STATE_HOME:-$HOME/.local/state}/memory-monitor}

# Every remaining no-op path exits 0 silently so periodic scheduling stays quiet.
[[ -d $data_dir && -r $lease && -f $collector ]] || exit 0
IFS=' ' read -r token sequence extra 2>/dev/null < "$lease" || exit 0
[[ $token =~ ^[A-Za-z0-9-]+$ && $sequence =~ ^[0-9]+$ && -z ${extra:-} ]] || exit 0
printf -v now '%(%s)T' -1
mtime=$(stat -c %Y -- "$lease" 2>/dev/null) || exit 0
((now - mtime <= max_age)) || exit 0
# A live collector owns this lock; never create a second sampler.
flock -n "$lock" true 2>/dev/null || exit 0
mkdir -p -- "$state_dir" || exit 0
log=$state_dir/collector.log
setsid bash "$collector" "$data_dir" >>"$log" 2>&1 < /dev/null
sleep 2
if flock -n "$lock" true 2>/dev/null; then
    printf '%(%Y-%m-%d %H:%M:%S %z)T autostart: collector exited on start; see %s\n' -1 "$log" >&2
    exit 1
fi
printf '%(%Y-%m-%d %H:%M:%S %z)T autostart: collector started; pid=%s lease=%s seq=%s\n' -1 \
    "$(cat -- "$data_dir/collector.pid" 2>/dev/null)" "$token" "$sequence"
