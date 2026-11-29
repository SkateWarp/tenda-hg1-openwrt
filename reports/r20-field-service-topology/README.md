# Tracing the subscriber VLANs through OMCI

The early r18 capture identifies an access-side GEM for each of five tagged VLANs. None of the six interworking termination points had a complete path to an Ethernet UNI in the saved bridge graph. The production resolver reproduces the field result of zero routes and six unresolved points. Later, with OMCC profile `0x86`, the OLT supplied a different graph. VLAN 100 subsequently carried a real PPPoE session. The archive does not establish which application uses any of the other VLANs.

## What the early bridge contained

The five VLAN filter records each contained one VID and forward operation `0x04`. Each filter shared its managed entity instance number with a class-47 bridge port. Following that port's type-5 pointer to the class-266 GEM interworking TP, then following the interworking TP's pointer to its class-268 network CTP, gives the following associations. The CTP also identifies the T-CONT. All five unicast CTPs were bidirectional. Two CTPs shared a T-CONT.

| VID | Filter / bridge port | GEM IW TP | Network CTP | GEM port ID | T-CONT instance | Alloc-ID |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 100 | 1 | 1 | 2 | 261 | 0x8000 | 261 |
| 200 | 2 | 2 | 3 | 389 | 0x8001 | 517 |
| 69 | 3 | 3 | 4 | 3983 | 0x8001 | 517 |
| 300 | 4 | 4 | 5 | 517 | 0x8002 | 773 |
| 400 | 5 | 5 | 6 | 645 | 0x8003 | 1029 |

All five interworking TPs had option 1 and pointed to MAC bridge service profile 0. Class 45 instance 0 existed. Its five saved class-47 ports all faced the network. The declared Ethernet PPTP at `0x0101` and VEIP at `0x0601` had no class-47 port linking either one to the bridge. The remaining class-281 multicast interworking TP referenced a downstream-only CTP with GEM port ID 4095. The capture had neither a type-6 bridge port pointing to that TP nor a priority mapper. Consequently the resolver emitted no path for any of the six TPs. The VLAN census at the time listed all five VIDs and had yet to record traffic in either direction. The field reads were taken several minutes apart. [Archive digests and replay results](evidence.json)

In G.988, the filter belongs to a bridge port. The bridge profile, TP type and typed pointer describe the attachment. A declared UNI can exist independently of the bridge. The same-bridge check matters on equipment exposing both PPTP and VEIP, since those two endpoints can receive different VLAN treatments. [ITU-T G.988, clauses 9.2.3–5, 9.3.4, 9.3.10–11](https://www.itu.int/rec/T-REC-G.988-202211-I/en) · [2024 amendment](https://www.itu.int/rec/T-REC-G.988-202403-I!Amd1/en) · [2025 amendment](https://www.itu.int/rec/T-REC-G.988-202505-I!Amd2/en)

## What changed in the later capture

With OMCC `0x86`, ports 1 and 2 pointed to the PPTP and VEIP respectively. Port `0xffff` pointed to multicast IW 1. Ports 3 through 7 referenced priority mappers 1 through 5. Their corresponding class-84 filters listed VIDs 100, 200, 69, 300 and 400, each with forward operation `0x10`. Two class-171 instances associated extended VLAN treatment with the separate UNI endpoints. The saved attributes identify those associations. The capture omitted the treatment table rows.

Mapper 1 had root pointer `0xffff`, and all eight P-bit branches referenced IW 1. In the separate field queue reads, VLAN 100 selected GEM 261, service ID 1 and queue 32 on both r18 and r19. The archive contains no equivalent queue observations for VIDs 200, 69, 300 or 400. The profile-`0x86` capture retained the network CTP pointers from the five unicast IWs, but omitted their option and service-profile attributes and the branches of mappers 2 through 5. It also omitted each bridge port’s bridge-profile pointer. Sequential instance numbers cannot supply any of those relationships. The later capture cannot establish the six-unresolved count seen earlier.

The smallest missing read for the four network-side mappings is the eight priority branch attributes on each of mappers 2–5 (class 130, attributes 2–9). To resolve the end-to-end graph independently in that same provisioning epoch, also retain class 47 attribute 1 on the affected ports, the mapper root pointer and TP type (class 130 attributes 1 and 13), and class 266 attributes 2–3 for the pointed IWs. Class 281 attributes 1–3 resolve the multicast CTP and record the multicast interworking option when an instance number overlaps a unicast IW. The driver deliberately reports a conflict for a priority branch with two indistinguishable IW targets. Capturing the complete graph and its conflict counts alongside these typed fields would distinguish that condition from missing relationships. The per-UNI traffic treatment additionally requires the applicable class 171 table rows. Each scalar is available through `omci-mib get CLASS INSTANCE ATTRIBUTE`. These are local read operations.

## Replay

The replay sends baseline OMCI messages through the production parser. With the early access-side edges it reproduces the field counts. Adding a PPTP port on another bridge leaves both counts unchanged. Adding a PPTP or VEIP port on bridge 0 resolves all five unicast routes. Each resulting route carries its captured GEM, T-CONT and allocation. Adding the multicast bridge port to the same bridge resolves the sixth path. Withdrawing the added ports restores the original counts. These additions are synthetic controls.

Run `python3 replay.py /path/to/prepared/openwrt` from this directory with the r20 sources, the MIPS toolchain, the kernel build and QEMU available. The native sanitizer build and the big-endian 4Kc MIPS run both passed. The test exercises the MIB store and resolver in software. Its results give no basis to assign voice, IPTV, multicast membership or Internet roles to the four unverified VLANs. [Replay fixture](early-bridge.c) · [Route resolver](../../overlay/target/linux/gpon-common/files-6.18/drivers/net/gpon/gpon_omci_service.inc)
