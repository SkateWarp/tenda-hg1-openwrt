# Routed VLAN ownership in a MIPS guest

A custom DHCP interface on VLAN 400 kept exchanging ICMP packets with an isolated provider when voice, IPTV or direct bridging requested the same outer tag. The PPPoE WAN on VLAN 100 also exchanged packets. The guest used the full HG1 SquashFS, its real netifd and the signed add-on packages. A separate native APK process reopened the package database after installation.

The voice conflict returned an error before the planner emitted any UCI batch. The saved, inactive IPTV profile stayed dormant when its split data VLAN conflicted with the custom interface. Applying the resulting plan and reloading netifd left that interface working. The direct bridge renderer rejected the same outer VLAN and emitted no matching redirect. The guest exchanged packets over the original tagged device after each check.

The guest used a Malta kernel and VirtIO Ethernet with the provider and LAN peers in private namespaces. This receipt covers the three collisions and the initial PPPoE and DHCP traffic checks. Simultaneous multicast delivery across four separate VLANs and traffic through a named double-tagged interface require separate results. [Package and check results](results.json)
