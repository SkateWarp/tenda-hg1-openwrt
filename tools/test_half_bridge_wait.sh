#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Exercise the shipped wait loop with a clock that only accepts whole seconds.
set -eu
helper=$(dirname "$0")/../packages/tenda-hg1-port-policy/files/hg1-half-bridge
tmp=$(mktemp)
trap 'rm -f "$tmp"' EXIT
sed -n '/^wait_dhcp() {/,/^}/p' "$helper" > "$tmp"
. "$tmp"

sleep() {
    [ "$1" = 1 ] || return 1
    [ "$clock_ok" = 1 ] || return 1
    elapsed_time=$((elapsed_time + 1))
}

dhcp_running() {
    checks=$((checks + 1))
    case "$mode" in
        start) [ "$elapsed_time" -ge "$changes_at" ] ;;
        stop)  [ "$elapsed_time" -lt "$changes_at" ] ;;
    esac
}

check() {
    mode=$1 changes_at=$2 clock_ok=$3 elapsed_time=0 checks=0
    result=1
    if wait_dhcp "$mode"; then result=0; fi
    if [ "$result:$elapsed_time:$checks" != "$4" ]; then
        echo "$mode at $changes_at returned $result after $elapsed_time seconds and $checks checks" >&2
        exit 1
    fi
}

for action in start stop; do
    check "$action" 0 1 0:0:1
    check "$action" 1 1 0:1:2
    check "$action" 3 1 0:3:4
    check "$action" 4 1 1:3:4
    check "$action" 1 0 1:0:1
done
echo 'All ten half-bridge wait cases passed'
