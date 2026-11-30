# Selecting an upstream GPON service for a routed IPv4 WAN

The HG1 has one upstream data SID per installed bidirectional service. Software transmission can fall back to its primary SID when a VLAN lookup misses. Carrying that fallback into a persistent hardware classifier could send another service through the primary queue. The HG1 low-level PON WAN setup now returns `-EOPNOTSUPP` before its first register or table write. Other boards and copper-only WAN setup keep their previous behavior.

The optional optical module supplies a root-only diagnostic at `/proc/gpon_upstream_owner`. Writing a decimal VID requests a snapshot. Reading the same file descriptor returns the VID, wire GEM Port-ID, Alloc-ID, transmit SID and physical queue, or `unavailable`. Separate opens have independent answers. The query reads cached installation state.

For a forwarded IPv4 packet, the companion script reads the selected netifd interface and asks the kernel which L3 device it uses for the supplied source, destination and LAN ingress. It follows a direct 802.1Q upper on `gpon0` and checks the route, devices and interface indices again after the owner query. A second routed WAN can resolve to its own queue while a bridged VLAN remains ineligible. The script requires `ubus`, `jsonfilter` and an `ip` build with detailed VLAN link reporting. The following command uses documentation addresses and an example LAN ingress.

```sh
sh tools/query_routed_upstream.sh wan br-lan 192.0.2.2 198.51.100.1
```

The script lives in the source repository. The `--vid-only` option reports the Linux route selection independently of the optical module. The route query models an unmarked IPv4 packet. It covers regular PPPoE and single-tag static or DHCP IPoE. A marked or VRF-dependent flow, PPPoE half-bridge, a stacked tag and alternate optical datapath policies need their own qualification.

The optical lookup follows the matching explicit ME 84 filter through its ME 47 bridge port, ME 266 interworking point and ME 268 CTP to the provisioned ME 262 allocation. The qualified subset uses forwarding operation 0x10 and the manual packet policy. The resolver requires a unique CTP, GEM and allocation, then checks the installation ledger and queue geometry under the lifecycle, FSM and OMCI locks. A primary result also requires the declared WAN VID and the confirmed primary CTP. An auxiliary result must agree with every published mapping for the VID. Provisional, withdrawn and conflicting state returns unavailable.

The regression used the production resolver and OMCI readers on native x86-64 with sanitizers and on big-endian MIPS in QEMU. A synthetic primary remained on SID 1, queue 32 while an auxiliary service moved from SID 11, queue 37 to SID 12, queue 38. During withdrawal and stale publication the auxiliary result became unavailable. The Linux namespace test used real VLAN devices, bridge membership and forwarding route lookups with synthetic netifd responses and a dummy PPP interface. Negotiated PPPoE remains a field check. The optical module and its GMAC consumer compiled against the configured MIPS Linux 6.18.63 tree. The existing service pool, shutdown, classifier ownership and downstream lookup regressions passed. [Qualification record](qualification.json)

A hardware classifier requires a revocable lease on the route and optical mapping. The CPU snapshot cannot stop a NIC flow from using an old SID during a VID-only reassignment or an intervening detach and reattach. Hardware programming must inhibit lookup, drain or acknowledge the old owner, revalidate the new service and publish it with a matching lifetime. The independent downstream requirement also remains open. It requires evidence that silicon rejects a foreign GEM before L34 translation. This branch is for offline qualification and has no corresponding firmware release or physical test.

The optical reservation and retirement contract is documented in [Retiring an upstream GPON service borrowed by the NIC](lifetime.md).
