#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Snapshot the existing GPON census and VLAN netdevices around the packet observer.
set -u
if [ "$#" -lt 3 ] || [ "$#" -gt 10 ]; then
    echo "usage: observe-service-vlans INTERFACE SECONDS VID [VID ...]" >&2
    exit 2
fi
dev=$1
seconds=$2
shift 2
cd "$(dirname "$0")" || exit 1

census() {
    if [ ! -r /proc/gpon_vlan ]; then echo "census=$1 state=unavailable"; return; fi
    awk -v point="$1" -v vids="$selected" '
        function member(list,v,  i,n,a,b) {
            n=split(list,a,",")
            for(i=1;i<=n;i++) {
                if(split(a[i],b,"-")==2) { if(v>=b[1]+0 && v<=b[2]+0) return 1 }
                else if(a[i] ~ /^[0-9]+$/ && v==a[i]+0) return 1
            }
            return 0
        }
        $1=="vlan1" && ($2=="rx" || $2=="tx" || $2=="provisioned") {rows[$2]=$3}
        $1=="vlan1" && $2=="unexpected-tx" {footer=1}
        END {
            if (!footer || !("rx" in rows) || !("tx" in rows) || !("provisioned" in rows)) {
                print "census=" point " state=incomplete"; exit
            }
            n=split(vids,a," ")
            for(i=1;i<=n;i++) printf "census=%s vid=%d provisioned=%d rx_seen_since_reset=%d tx_seen_since_reset=%d\n",
                point,a[i],member(rows["provisioned"],a[i]),member(rows["rx"],a[i]),member(rows["tx"],a[i])
        }' /proc/gpon_vlan
}

logical_links() {
    [ -r /proc/net/vlan/config ] || return 0
    awk -v parent="$dev" -v vids="$selected" '
        BEGIN {n=split(vids,a," "); for(i=1;i<=n;i++) want[a[i]+0]=1}
        $2=="|" && $4=="|" && $5==parent && (($3+0) in want) && $1~/^[a-zA-Z0-9_.-]+$/ {print $1,$3}
    ' /proc/net/vlan/config | while read -r name vid; do
        path=/sys/class/net/$name
        idx=$(cat "$path/ifindex") && rx=$(cat "$path/statistics/rx_packets") &&
            tx=$(cat "$path/statistics/tx_packets") || continue
        printf 'logical=%s interface=%s ifindex=%s vid=%s rx_packets=%s tx_packets=%s\n' "$1" "$name" "$idx" "$vid" "$rx" "$tx"
    done
}

selected="$*"
census before
logical_links before
./vlan-delivery "$dev" "$seconds" "$@"
status=$?
logical_links after
census after
if [ -r /proc/gpon_vlan ] && command -v gpon-vlan-check >/dev/null 2>&1; then
    gpon-vlan-check >/dev/null 2>&1
    case "$?" in 0) result=clear;; 1) result=findings;; *) result=unavailable;; esac
    echo "gpon_vlan_check=$result"
fi
exit "$status"
