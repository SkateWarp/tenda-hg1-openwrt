# Routed VLAN ownership in a MIPS guest

A custom DHCP interface on VLAN 400 kept exchanging ICMP packets with an isolated provider when voice, IPTV or direct bridging requested the same outer tag. The PPPoE WAN on VLAN 100 also exchanged packets. The guest used the full HG1 SquashFS, its real netifd and the signed add-on packages. A separate native APK process reopened the package database after installation.

The voice conflict returned an error before the planner emitted any UCI batch. The saved, inactive IPTV profile stayed dormant when its split data VLAN conflicted with the custom interface. Applying the resulting plan and reloading netifd left that interface working. The direct bridge renderer rejected the same outer VLAN and emitted no matching redirect. The guest exchanged packets over the original tagged device after each check.

The guest used a Malta kernel and VirtIO Ethernet. The provider and client operated in private network namespaces. [Package and collision results](results.json)

## Named outer VLAN and inner interface

Voice used the named `access` 802.1Q device on VLAN 400. A separate user interface used `access.77` on the same parent. The provider endpoint on VLAN 400 recorded two echo requests and two replies for the voice path. A raw capture on the provider Ethernet interface recorded four requests and four replies for the nested interface, each carrying outer VID 400 and inner VID 77 with TPID 0x8100 on both tags. An initial filtered capture on a VLAN subinterface missed the nested packets, prompting the raw-port check. PPPoE on VLAN 100 also exchanged traffic while both interfaces were up. [Named VLAN packet results](named-outer-and-inner.json)

## Concurrent services

In a second configuration, PPPoE used VLAN 100, a dedicated voice route used 200, IGMP membership used 300 and IPTV data used 400. A separate customer interface used VLAN 500. The membership report for the synthetic group appeared on VLAN 300 and stayed off VLAN 400. The provider sent a multicast datagram on 400 and the subscribed untagged LAN client received it with its original source address and expected payload. The custom interface on 500 exchanged packets, and the PPPoE and voice paths still carried traffic after the multicast delivery. [Concurrent gateway service results](independent-gateway-services.json)
