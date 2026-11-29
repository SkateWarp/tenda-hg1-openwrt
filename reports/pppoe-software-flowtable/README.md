# Software flow offload on an IPv4 PPPoE WAN

Port-policy 25 keeps downstream software forwarding active when the WAN firewall zone contains only the IPv4 PPPoE interface. On the signed policy 24 image, removing the inactive WAN6 network from this zone removed the PPP interface from firewall4's ingress hooks. IPv4 routing and source NAT still worked. Each of the 256 measured downstream TCP data packets took the ordinary forwarding path.

The default configuration provides a clue. netifd reports `gpon0.100` as the WAN carrier and `pppoe-wan` as its Layer 3 device. The default, inactive WAN6 interface also reports `pppoe-wan` as its carrier because it points to `@wan`. With both networks in the zone, firewall4's software flowtable included `br-lan`, `gpon0.100`, and `pppoe-wan`. Selecting only WAN removed the third hook. This also explains how a connection marked `[OFFLOAD]` could keep taking the slow path on download.

## Change

The policy installs a firewall4 script include for routed PPPoE when software offload is eligible. After firewall start or reload the include reads netifd's live WAN status. It adds the negotiated PPP interface only if the existing software table already covers the WAN carrier. It checks the kernel PPP device type and preserves the hooks selected by firewall4. An existing PPP hook, a down session, a carrier outside the selected zones, or a table with hardware offload enabled requires no action. Firewall4's normal interface-up hotplug runs the same include after PPP redials.

## Packet evidence

The test booted the complete signed OpenWrt root filesystem on a big-endian MIPS Malta kernel with two virtual Ethernet ports. The LAN client and access concentrator each ran in a separate network namespace, connected to the guest through isolated TAP interfaces. The LAN client established a TCP socket over the guest's NAT and a real PPPoE session on VLAN 100. After warm-up it sent 256 blocks of 768 bytes, each of which the WAN endpoint verified and echoed. Both endpoints therefore received 196,608 measured bytes in every trial, and the provider saw the guest's translated PPP address. A counter on the forward hook at priority −10 counted packets taking the ordinary routing path, independently of the conntrack flag.

| Policy and condition | TCP marked offloaded | Ordinary upload packets | Ordinary download packets |
| --- | --- | ---: | ---: |
| Policy 24, off | No | 258 | 256 |
| Policy 24, default WAN + WAN6 | Yes | 0 | 0 |
| Policy 24, IPv4 WAN only | Yes | 0 | 256 |
| Policy 25, IPv4 WAN only | Yes | 0 | 0 |
| Policy 25, firewall reload | Yes | 0 | 0 |
| Policy 25, software fallback | Yes | 0 | 0 |
| Policy 25, PPP redial | Yes | 0 | 0 |
| Policy 25, off | No | 258 | 256 |

The guest installed the signed upgrade through APK and reopened its package database in a separate process. The upgraded helper passed the affected IPv4-only configuration, a firewall reload, the hardware-to-software policy fallback, and an actual PPP disconnect and redial. Removing WAN from every zone kept the PPP hook absent. Turning acceleration off removed the managed include and the flowtable. The companion JSON records direction-specific counters, artifact hashes and the exact scope of the guest controls. [Measurements](measurements.json)

The test exercised netifd, firewall4, nftables, PPPoE and conntrack in the guest. Physical ASIC NAT and sustained throughput require measurement on the board. A separate policy conflict remains in this release. The standard Firewall page writes firewall defaults directly, whereas the GPON acceleration selector writes the board's requested policy. The guest control set the equivalent native UCI values, enabling software flow offload and explicitly disabling hardware flow offload. Reapplying the saved disabled board policy then removed the flowtable. This control used UCI directly. The package change here concerns PPP ingress registration.
