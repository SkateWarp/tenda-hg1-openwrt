# PPPoE half-bridge download offload

Port policy 27 can forward established IPv4 TCP downloads through the Linux software flowtable on the negotiated PPP interface. The selected Ethernet client keeps the same IPv4 handoff, DHCP lease and gateway. Its uploads continue through the half-bridge’s normal interface, source-address and MAC checks. The feature is off by default, including upgrades from systems that had enabled software acceleration in router mode.

Enable download flow offload on the WAN’s PPPoE half-bridge protocol form, or set `network.wan.half_bridge_download_offload=1` and apply the network policy. The CLI command `hg1-half-bridge offload-status` reports two booleans. `requested` describes the WAN configuration. `enabled` confirms the live rules still match the dedicated PPP flowtable and its authorized enrollment rule. A traffic measurement is required to establish that a particular connection actually used the table.

## Which packets qualify

The first packets follow normal Linux forwarding. After firewall4 accepts an upload from the selected MAC and negotiated /32 on the current LAN-to-PPP interfaces, a later rule may enroll its established, client-initiated TCP connection. Only PPP ingress is hooked, so only the return path can hit this table. DHCP, untracked traffic, UDP, IPv6, other interfaces, and LAN-originated upload packets retain their existing behavior. VLAN translation or an independently enabled global offload policy makes the dedicated table ineligible.

The ordinary half-bridge ownership decision is terminal for its two LAN/PPP directions. The generated ruleset inserts these two checks before firewall4’s generic flow-enrollment statement. If an administrator enables global offload while the handoff is active, unrelated firewall changes still apply and the half-bridge uses ordinary forwarding. Other interface pairs keep the administrator’s firewall policy.

## When a lease or firewall changes

The helper owns one randomly named flowtable and enrollment chain per installation. It requires exclusive creation and compares the complete installed rules with the recorded objects, including their nft handles. It removes its two objects in one transaction before changing the DHCP service, route, neighbor or selected client. A failed retirement blocks the replacement handoff. Failure to create optional offload state leaves the ordinary handoff available.

A firewall4 reload retires the private table within its ruleset transaction. The DHCP service’s procd trigger then reconciles the optional table against the current half-bridge session. A delayed reload event cannot start DHCP or reopen a stopped handoff. Firewall stop also removes the table. The stock router-mode software flowtable continues to use its existing configuration and lifecycle.

## Packet and lifecycle checks

The lab booted the released r22 full SquashFS on a big-endian MIPS Malta kernel, with an isolated PPPoE peer on VLAN 100 and a separate wired client. The guest installed the signed policy 27 APK and reopened its package database. The substitute kernel and virtual network limit these measurements to the Linux packet path. A receiver on each side checked 128 blocks of 768 bytes per measurement. The four phases kept one authenticated PPP session and one TCP socket open. The hook counts reflect Linux packets at each observation point.

| Phase | Observed at PPP ingress, before / after flowtable | Ordinary forward, upload / download | Verified bytes per direction |
| --- | ---: | ---: | ---: |
| Default, off | 128 / 128 | 130 / 128 | 98,304 |
| Private download software flowtable | 128 / 0 | 130 / 0 | 98,304 |
| Administrator enables global offload | 128 / 128 | 130 / 128 | 98,304 |
| Global offload removed, private table re-enrolled | 128 / 0 | 130 / 0 | 98,304 |

The competing-global phase also applied a new firewall rule and exercised private LAN management. The kernel’s standard global table was present, the new rule counted real gateway traffic, and the half-bridge connection stayed on the normal path in both directions. A separate transition began with an already offloaded router-mode connection. Entering half-bridge policy cleared its cached flag while keeping the same PPP and LAN interface indices, even when global offload was requested on both sides of the transition.

During an injected failure of the atomic retirement transaction, the guest kept the original DHCP process, route, neighbor, forwarding rule and hot connection. Once retirement succeeded, the former client’s idle connection lost its offload flag before the next selected MAC obtained the existing /32. The former client’s DHCP request timed out and the replacement client reached the synthetic WAN. When optional flowtable creation was unavailable, ordinary forwarding still worked. An explicit sync installed the table once the kernel operation was available again. A separate check changed the synthetic PPP address while the interface index stayed fixed. The old idle connection lost its cached flag as soon as the address stopped matching. Once netifd had accepted the new address, the helper installed a fresh handoff and flowtable on the same interface. The lab supplied the replacement address through netifd’s PPP notification interface. These results establish software packet handling and session isolation in the exercised cases. A physical speed measurement is still needed to quantify any improvement on the HG1. [Machine-readable results](qualification.json)
