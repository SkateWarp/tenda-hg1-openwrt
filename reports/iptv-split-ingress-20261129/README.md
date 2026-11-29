# Split IPTV VLAN ingress

The signed r18 gateway image runs port policy 21 and IPTV release 12. The split IPTV profile uses one VLAN for IGMP membership and another for IPv4 UDP streams. In a two-link MIPS Malta fixture, the gateway routed an Internet interface on VLAN 100, bridged VLAN 80 directly, sent membership reports on VLAN 60 and received streams on VLAN 70.

With release 12, the LAN subscriber received all 24 test payloads from the configured stream VLAN. It also received all 12 multicast payloads injected on the membership VLAN. Neither the unassigned VLAN nor the direct bridge VLAN delivered those probes to the untagged subscriber. The proxy uses the membership bridge as its upstream multicast interface. A multicast UDP packet on the membership link could therefore take the same routed path as a stream redirected from the data link.

Release 13 adds an ingress filter on each link when the membership and stream VLANs differ. The membership link drops IPv4 multicast UDP locally and continues to carry IGMP and the interface's address configuration. The data link drops IGMP before the existing multicast redirect. Each filter records its device, ifindex and action cookie so removal can preserve rules installed by other services. Selecting a shared VLAN removes both split-profile guards. The changed IPTV APK works with the installed gateway settings package at release 12. The signed MIPS package used in these runs has SHA-256 `247a4b7da1aaf3f722d73bbf1cf62b595ce3302c573c1548b7b1c0ec92bb31e5`.

On the same guest, upgrading the IPTV package to release 13 preserved all 24 stream datagrams in order. The subscriber received 3,672 payload bytes with the sender's SHA-256. It received zero of the 12 injected multicast UDP datagrams on each of the membership, unassigned and directly bridged VLANs. The data link dropped all 12 injected IGMP packets before the redirect. The subscriber's IGMP reports appeared on the membership VLAN. The direct bridge still passed a tagged Ethernet frame byte for byte in both directions.

A separate Ethernet listener counted six of six UDP controls on the stream VLAN in both package versions. Neither version forwarded the synthetic IPv4 multicast ICMP echo or experimental protocol 253 probes to the untagged LAN across any of the three tested input VLANs. These observations cover the shipped firewall and the tested protocols.

Changing the split profile to one shared VLAN withdrew all three split filter receipts. A fresh subscription appeared upstream before the sender emitted its test stream. All 24 datagrams arrived over the common membership and data VLAN.

The full image's LuCI routed services page exposed separate membership and data VLAN controls, rejected an assignment that conflicted with the direct bridge, and retained the submitted VLANs after Save & Apply and a new navigation. A guest-side UCI read confirmed the saved values. Release 13 changes the IPTV service and its traffic control helper. The LuCI form is identical in both versions.

On a fresh Ethernet image, 15 package lifecycle checks passed. Installation left IPTV disabled. The service preserved a conflicting filter owned by another service, and removing IPTV released its VLANs for direct bridging. A factory reset retained IPTV 13 and gateway services 12 and restored their packaged settings.

The tests use the signed HG1 userspace, a substitute 32 MiB MIPS Malta kernel and two VirtIO Ethernet links in a private namespace. The viewer, service addresses and multicast were synthetic. These tests exercise the IPv4 multicast router, firewall, proxy, VLAN handling and traffic control. Physical GPON timing, optical provisioning and IPv6 MLD require separate tests.
