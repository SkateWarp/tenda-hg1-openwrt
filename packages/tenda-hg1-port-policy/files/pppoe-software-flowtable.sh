# SPDX-License-Identifier: GPL-2.0-only
# firewall4 runs this include under its ruleset lock after start and reload.
# Linux may match a software flow on the PPP input device after decapsulation.
# netifd reports that device separately from the WAN's Ethernet carrier.
table=$(nft list flowtable inet fw4 ft 2>/dev/null) || exit 0
case "$table" in *'flags offload'*) exit 0 ;; esac

status=$(ubus call network.interface.wan status 2>/dev/null) || exit 0
[ "$(jsonfilter -s "$status" -e '@.up')" = true ] &&
    [ "$(jsonfilter -s "$status" -e '@.proto')" = pppoe ] || exit 0
ppp=$(jsonfilter -s "$status" -e '@.l3_device') || exit 0
carrier=$(jsonfilter -s "$status" -e '@.device') || exit 0
for name in "$ppp" "$carrier"; do
    case "$name" in ''|.|..|*[!a-zA-Z0-9_.-]*) exit 0 ;; esac
    [ "${#name}" -le 15 ] || exit 0
done
[ "$(cat "/sys/class/net/$ppp/type" 2>/dev/null)" = 512 ] || exit 0

# Retain firewall4's choice of zones and every existing hook. With the usual
# WAN6 alias the PPP device is already present, even on an IPv4-only link.
case "$table" in *"\"$carrier\""*) ;; *) exit 0 ;; esac
case "$table" in *"\"$ppp\""*) exit 0 ;; esac
nft "add flowtable inet fw4 ft { hook ingress priority filter; devices = { \"$ppp\" }; }"
