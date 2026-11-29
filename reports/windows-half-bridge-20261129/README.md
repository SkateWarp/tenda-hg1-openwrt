# Windows IPv4 half-bridge with an empty neighbor cache

Windows 11 PE obtained the PPP IPv4 address from the r23 half-bridge package, resolved its gateway and downloaded a 1 MiB test file over HTTPS. The router ran the actual OpenWrt userspace under a MIPS Malta 6.18.63 kernel. Its tagged PPPoE session terminated on an isolated access concentrator. Windows PE used the 24H2 amd64 kernel, build 26100.1742, and an emulated Intel Ethernet interface. The test LAN and WAN had no route to the host network or Internet.

The guest verified and installed the signed r23 APK, then opened the package database again in a fresh process. Its SHA-256 was `26ce14e60b9d0648548c6f7394a18ef4a04fa74c1f275f14376e12cf40122a31`. Windows acquired the reserved /32 through DHCP and installed an on-link host route to the private gateway and a default route through it. The test cleared the Windows gateway neighbor before transmitting. Windows subsequently marked the gateway reachable. A passive ARP observer saw three address-conflict probes for the lease, no conflicting claims, and three gateway requests with three replies.

Windows bound the test traffic to the leased address. It received three echo replies from the gateway and three from the remote test WAN. HTTP and HTTPS both returned 200. For HTTPS the client trusted the lab CA and verified the WAN server's IP address against its certificate. The received file was 1,048,576 bytes and its independently computed SHA-256 was `fbbab289f7f94b25736c58be46a994c441fd02552cc6022352e3d86d2fab7c83`. A separate MIPS test verified lease and DNS replacement across PPP reconnection.

## Reproducing the failed gateway lookup

A second bench isolated the Linux source-validation behavior observed during the physical trial. A fresh Linux routing namespace retained the PPP address on its WAN interface, removed the local /32 route and routed that address to the selected Ethernet client. Three cold boots of the same Windows image used the same DHCP server, reserved address, gateway, interface and WAN HTTP endpoint. Between boots the operator changed only reverse-path filtering on the handoff LAN. Both route entries were present in Windows in every run.

| LAN reverse-path filtering | Gateway ARP replies / requests | Gateway echoes | WAN echoes | Source-bound HTTP |
| --- | ---: | ---: | ---: | --- |
| Disabled | 0/24 | 0/3 | 0/3 | Timed out |
| Loose | 3/3 | 3/3 | 3/3 | 200 |
| Disabled again | 0/24 | 0/3 | 0/3 | Timed out |

In each run DHCP returned two acknowledgements. No device claimed the client's address during conflict detection. The router forwarded nine packets in each direction during the successful run. The disabled runs forwarded none. The echo counts include only replies from the requested address. Windows also counted a locally generated destination-unreachable message in its first and third ping summaries.

On this Linux kernel the fast source check can reject a packet whose source is still assigned to another interface on the router, even after removal of the local host route. Loose reverse-path filtering on the handoff LAN makes the kernel look up the return route to the client. r23 applies that setting when effective validation was disabled and restores the previous interface setting when it withdraws the session. Its forwarding rules continue to restrict upstream traffic to the reserved client MAC and IPv4 address. In a separate test, changing that MAC blocked traffic and incremented the firewall drop counter.

The previous package also resolved the gateway in a normally provisioned Malta guest. Runtime routing history can affect which source-validation path the kernel takes. The three cold Windows boots establish the cause on the fresh Linux reproducer. The physical HG1 trial recorded the Windows lease, routes, incomplete gateway neighbor and failed HTTPS request. Its ARP frames were not captured. An r23 test with the physical ASIX adapter and ISP remains open. [Physical field record](https://github.com/SkateWarp/tenda-hg1-openwrt/blob/8e3cd6141d7741c050a3d5f5fbbaa71a6133f884/reports/optical-live-o3-pll-20261129/vlan100-half-bridge.md) · [Verified r23 implementation](https://github.com/SkateWarp/tenda-hg1-openwrt/commit/46d45d6cfc3b12143e8868b594358e3e138b4d77) · [Signed release candidate](https://github.com/SkateWarp/tenda-hg1-openwrt/blob/fea49e8eec0da4b1ea0049a380f28b161d7fca9b/reports/r20-policy23-candidate-20261129/README.md)
