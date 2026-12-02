#!/usr/bin/env bash
# Sourced by collector.sh and the synthetic parser tests. Bash 4.4+.
mm_normalize() {
    [[ $1 =~ ^[0-9]+$ ]] || return 1
    REPLY=$1
    while [[ ${#REPLY} -gt 1 && $REPLY == 0* ]]; do REPLY=${REPLY:1}; done
}
mm_le() {
    [[ ${#1} -lt ${#2} || ( ${#1} -eq ${#2} && ( $1 == "$2" || $1 < $2 ) ) ]]
}
mm_kib_to_bytes() {
    local digits=$1 result= carry=0 digit i
    for ((i=${#digits}-1;i>=0;i--)); do
        digit=$((10#${digits:i:1} * 1024 + carry))
        result="$((digit % 10))$result"
        carry=$((digit / 10))
    done
    if ((carry)); then result="$carry$result"; fi
    mm_normalize "$result"
}
mm_read_meminfo() {
    local content key value unit extra total= available= seen_total=0 seen_available=0
    MM_MEMINFO_ERROR="cannot read meminfo"
    content=$(< "$1") || return 1
    MM_MEMINFO_ERROR="meminfo exceeds size limit"
    [[ ${#content} -lt 65536 ]] || return 1
    while read -r key value unit extra; do
        case $key in
            MemTotal:|MemAvailable:)
                MM_MEMINFO_ERROR="$key invalid unit or trailing fields"
                [[ $unit == kB && -z $extra ]] || return 1
                MM_MEMINFO_ERROR="$key invalid or overflowing KiB count"
                mm_normalize "$value" || return 1
                value=$REPLY
                mm_le "$value" 18014398509481983 || return 1
                MM_MEMINFO_ERROR="duplicate $key"
                if [[ $key == MemTotal: ]]; then
                    ((seen_total == 0)) || return 1
                    total=$value; seen_total=1
                else
                    ((seen_available == 0)) || return 1
                    available=$value; seen_available=1
                fi
                ;;
        esac
    done <<< "$content"
    MM_MEMINFO_ERROR="missing MemTotal or MemAvailable"
    ((seen_total == 1 && seen_available == 1)) || return 1
    MM_MEMINFO_ERROR="zero total or available exceeds total"
    [[ $total != 0 ]] && mm_le "$available" "$total" || return 1
    MM_MEMINFO_ERROR=
    mm_kib_to_bytes "$total"; MM_TOTAL_BYTES=$REPLY
    mm_kib_to_bytes "$available"; MM_AVAILABLE_BYTES=$REPLY
}
