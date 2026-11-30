# SPDX-License-Identifier: GPL-2.0-only
# firewall4 holds fw4.lock here. Have procd run the ordinary session
# reconciliation after reload using its normal lock order.
[ ! -s /var/run/hg1-half-bridge/session ] ||
    ubus call service event '{"type":"hg1.half-download.reload","data":{}}' >/dev/null
