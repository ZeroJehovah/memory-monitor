#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C
script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
source "$script_dir/collector-lib.sh"
if [[ $# -lt 1 || $# -gt 2 ]]; then
    printf 'Usage: bash collector.sh SHARED_DIRECTORY [INTERVAL_SECONDS]\n' >&2
    exit 2
fi
data_dir=$1
interval=${2:-1}
[[ $interval =~ ^[1-9][0-9]?$ ]] && ((interval <= 10)) || exit 2
[[ -d $data_dir && -w $data_dir ]] || { printf 'Shared directory is not writable.\n' >&2; exit 1; }
exec 9>"$data_dir/collector.lock"
flock -n 9 || { printf 'A collector already owns this directory.\n' >&2; exit 3; }
kernel=$(< /proc/sys/kernel/osrelease)
case ${kernel,,} in
    *microsoft*wsl2*) wsl_version=2 ;;
    *microsoft*) wsl_version=1 ;;
    *) printf 'This collector must run inside WSL.\n' >&2; exit 1 ;;
esac
read -r session < /proc/sys/kernel/random/uuid
sequence=0
temporary="$data_dir/.snapshot-$session.tmp"
child=
cleanup() {
    trap - EXIT TERM INT HUP
    if [[ -n $child ]]; then kill "$child" 2>/dev/null || true; wait "$child" 2>/dev/null || true; fi
    rm -f -- "$temporary"
    rm -f -- "$data_dir/collector.pid"
}
trap cleanup EXIT
trap 'exit 0' TERM INT HUP
printf '%s\n' "$$" > "$data_dir/collector.pid"
lease_token= lease_sequence= last_progress=$SECONDS
# The window owns the lease. A new token requires a new explicitly started collector.
for ((attempt=0;attempt<15;attempt++)); do
    if IFS=' ' read -r lease_token lease_sequence lease_extra 2>/dev/null < "$data_dir/viewer.lease" &&
       [[ $lease_token =~ ^[a-zA-Z0-9-]+$ && $lease_sequence =~ ^[0-9]+$ && -z $lease_extra ]]; then break; fi
    lease_token=; sleep 1 & child=$!; wait "$child"; child=
done
[[ -n $lease_token ]] || { printf 'No running viewer lease; collector stopped.\n' >&2; exit 1; }
log() { printf '%(%Y-%m-%d %H:%M:%S %z)T [WSL collector] %s\n' -1 "$*" >&2; }
last_error=
while :; do
    token= number= extra=
    if ! IFS=' ' read -r token number extra 2>/dev/null < "$data_dir/viewer.lease"; then log "viewer lease removed or unreadable; stopping"; break; fi
    [[ $token == "$lease_token" && $number =~ ^[0-9]+$ && -z $extra ]] || { log "viewer lease changed or malformed; stopping"; break; }
    if [[ $number != "$lease_sequence" ]]; then lease_sequence=$number; last_progress=$SECONDS; fi
    ((SECONDS-last_progress < 20)) || { log "viewer lease did not advance for 20s; stopping"; break; }
    sleep "$interval" & child=$!
    error=
    if mm_read_meminfo /proc/meminfo; then
        sequence=$((sequence+1))
        printf -v sampled_at '%(%s)T' -1
        printf -v payload 'format=1\nsession=%s\nsequence=%s\nsampled_at=%s\ntotal_bytes=%s\navailable_bytes=%s\nwsl_version=%s\n' \
            "$session" "$sequence" "$sampled_at" "$MM_TOTAL_BYTES" "$MM_AVAILABLE_BYTES" "$wsl_version"
    else
        error="/proc/meminfo: $MM_MEMINFO_ERROR"
        payload=$'error=meminfo\n'
    fi
    if ! printf '%s' "$payload" > "$temporary"; then
        error="cannot write $temporary"
    elif ! mv -f -- "$temporary" "$data_dir/wsl.snapshot"; then
        error="cannot replace $data_dir/wsl.snapshot"
    fi
    if [[ $error != "$last_error" ]]; then
        log "${error:-recovered}; sequence=$sequence"
        last_error=$error
    fi
    wait "$child"; child=
done
