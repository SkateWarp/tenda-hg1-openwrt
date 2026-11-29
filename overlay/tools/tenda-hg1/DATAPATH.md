# HG1 routing, transparent VLANs and acceleration

This increment targets the Tenda HG1, using OpenXpon revision
`17e9e8348e529798e09430a290796ec37ebb1290` and Linux 6.18.63.
It is a hardware-unvalidated candidate. Optical startup and persistence follow
[the current runtime design](OPTICS-PERSISTENCE.md); compiling these features
does not establish a working physical GPON link.

## Router policy

`hg1.main.mode=router` uses the normal OpenWrt network stack: a private LAN,
dnsmasq, PPPoE or IPoE on `gpon0` / `gpon0.<VID>`, firewall4, masquerading,
and automatic IPv6 prefix delegation when selected. PPPoE has MTU 1492,
120 seconds of LCP tolerance, persistence and a 5-second retry holdoff.
Explicit device sections keep the underlying PPPoE Ethernet link at MTU 1500
while `network.wan.mtu` controls the PPP payload. Without that separation,
netifd applied 1492 to the implicit lower device and pppd negotiated 1484.
Owned lower-device overrides are removed when leaving PPPoE router mode.
Selecting a WAN protocol in the web UI now enables that WAN; previously
the qualification profile's `auto=0` could remain in effect.

`hg1.main.acceleration` selects `off`, `software` or `hardware`.
The default is `off`. In manual router mode, `hardware` asks firewall4 for software flow offload
with hardware offload; unsupported flows remain on the CPU. Automatic OMCI treatment inhibits hardware offload, while explicit user VLAN translation inhibits both forms. [The packet-policy guide](OMCI-SERVICE-POLICY.md) describes endpoint selection and the automatic/manual boundary. It does not
promise that a flow actually reached the ASIC.

The RTL9602C backend programs IPv4 TCP/UDP NAPT for one WAN next hop,
including PPPoE with an optional 802.1Q service VLAN. IPv6,
ICMP, unsupported encapsulations, exhausted hash buckets and other declined
flow shapes use software.

## Changing the service VLAN online

GPON service VLAN in Identity and optics is a local hint that selects the primary data GEM. The GPON module in package release 2 accepts a changed hint while optics are active. It closes CPU admission and inhibits accelerated forwarding before publishing the new value. The regular poll retires the previous data owner before issuing a replacement. A new hint starts a fresh settling interval for a provisional GEM selection. Active allocations still authorized by PLOAM or by a supported ME 262 compatibility profile remain in the allocation ledger until withdrawn. The module keeps the optical activation and subscriber identity in place.

Save & Apply in LuCI reloads the optical service, which applies the saved VID through the port-policy package while the optical session is running. It uses GPON service VLAN when set, the WAN device VLAN when the field is empty, and default GEM selection in full passthrough. A deferred or refused update appears as a pending service VLAN in LuCI. Optical recovery remains available and a manual recovery retries the saved service VLAN once optics are running. A save that also changes the staged optical identity remains pending until an optical restart or reboot.

Writes to `onu_wan_vlan` accept VID 0 for automatic selection and VIDs 1 through 4094. Reads use decimal so a configuration rollback restores the last accepted hint. Hardware setup converges on subsequent polls. A refused offload gate leaves the accepted value in place. A successful write may interrupt routed traffic while retiring the previous owner. The existing OMCI selection rules still apply when the OLT supplies no explicit VID-to-GEM mapping. Hardware forwarding and continued O5 registration during a VID change need a live OLT test.

## PPPoE half bridge

Half bridge terminates PPPoE on the configured WAN and assigns the negotiated IPv4 address to one Ethernet client identified by MAC address. The WAN lease uses a /32 mask and DHCP classless routes to the LAN gateway. DNS servers come from the active WAN and DHCP advertises the PPP MTU. Other devices can use the management LAN address with static addressing. Flow offload is disabled in this mode.

The port policy package listens for netifd WAN and LAN lifecycle events. It keeps the PPP address on its interface and substitutes a main-table host route through the Ethernet bridge. A permanent neighbour binds that route to the selected MAC. Firewall4 forwards the handed-off address in both directions and exempts it from router NAT rules. When a session ends, the helper closes forwarding, retires its DHCP instance and deletes the route and neighbour. It restores the local route if the old PPP interface still owns the address. A reconnect programs the new address and uses a new two-minute DHCP lease. Saved router DHCP preferences resume when router mode returns.

## Direct bridge VLANs in router mode

Router mode can bridge selected tagged services while terminating others locally. Enter the outer VLAN ID used on Ethernet in `hg1.main.bridge_vlan`. With automatic OMCI treatment this is the local VLAN after the operator's rules. With manual translation it is the VLAN after the configured downstream transformation. The two physical ports forward selected frames directly in both directions. The direct rule preserves the Ethernet frame and its tags. The normal upstream translation, when configured, applies at GPON egress.

Configure Internet, voice and IPTV only on the services to be terminated locally. A VLAN assigned to an active local interface, voice, IPTV membership or IPTV data is rejected as a direct bridge before the network is stopped. WAN protocol Disabled allows a direct-only configuration with local Ethernet management. Up to 32 tagged VLANs can be selected individually. The separate passthrough mode carries the full trunk, including untagged frames.

Direct bridging uses software traffic control. The planner keeps the GPON link up with an unnumbered interface and enables reception of foreign destination MAC addresses on both ports. Hardware flow offload is disabled while direct bridge VLANs are active. Replacing the settings removes the managed classifiers and can restore the prior batch if the transaction fails.

## Routed voice and IPTV

The gateway services package applies its own named netifd and firewall4 objects in router mode. Voice routes use a separate IPv4 routing table. The selected destinations fail closed while the voice WAN is down. The Internet PPPoE interface retains its own default route.

The IPTV proxy joins groups on a logical interface with the membership VLAN as its only bridge port. For a separate data VLAN, an ingress filter delivers IPv4 multicast to that same logical interface and closes the data VLAN to other traffic. Membership reports go out through the control port. The data VLAN stays outside the bridge. The proxy uses the OpenWrt omcproxy source and the kernel multicast routing table. Its realm scope includes administratively scoped IPTV groups such as `239.255.0.0/16` and keeps `224.0.0.0/24` local. [OpenWrt omcproxy](https://github.com/openwrt/omcproxy/tree/3abb601ab77f5e914a3203e5d0c8ae7fb1579bae) · [Broadband Forum TR-156](https://www.broadband-forum.org/pdfs/tr-156-4-0-0.pdf) · [RFC 2365](https://datatracker.ietf.org/doc/html/rfc2365)

## Driver modes and older policy packages

The Ethernet driver exposes `hg1_datapath_mode` under `/sys/module/rtl9602c_eth/parameters`. In `managed` mode the optical driver applies the selected OMCI packet policy. In `manual` mode the CPU receives raw VLAN tags and the switch uses the routed port isolation masks. In `passthrough` mode the switch admits every VLAN on the copper trunk and directs traffic through the software bridge. Both network devices must be down to change modes. If the shared MAC is still serving OMCI, the driver pauses optical reconciliation, updates the switch VLAN table and learning policy, and resumes reconciliation after the change. A failed update restores the preceding switch policy. If restoration also fails, both network devices refuse to reopen until a successful retry or reboot.

For a provider that offers PPPoE on VLAN 100, open **GPON → VLAN forwarding**, select **Local services** and set **Operator VLAN rules** to **Keep the GPON tags for local configuration**. Leave **GPON service VLAN (OMCI)** empty to take the outer VID from the WAN device. Under **Network → Interfaces**, edit **WAN**, choose **PPPoE** and enter `gpon0.100` as the device. Fill in **PAP/CHAP username** and **PAP/CHAP password** as required by the provider. For IPv4 only, open **Advanced Settings** and set **Obtain IPv6 address** to **Disabled**. In this configuration DHCP clients on the LAN use the ONT as their gateway. To hand the negotiated IPv4 address to one client, switch the WAN protocol to **PPPoE half bridge** and enter its **Ethernet client MAC**. With a bare or single 802.1Q optical WAN and no direct bridges or translation rules, both protocols preserve the provider tags and use the routed switch port masks independently of hardware offload.

The legacy `hg1_vlan_passthrough` file still reports `Y` for passthrough and `N` for managed mode and accepts the original boolean inputs. The optional manual mode adds one read-back value, `manual`. An older port-policy package sees that value as a change and writes its own requested boolean. If its transaction fails, writing the saved `manual` token restores the exact forwarding mode.

The read-only `hg1_l34_ingress_isolated` capability reports `N` on this implementation. The optical driver installs GEM 4095 alongside the primary data GEM and enables the global non-multicast pass setting at register `0x4080`. The upstream classifier assigns the primary SID. It provides no evidence that a downstream packet was admitted on that GEM before NAT lookup. The current Ethernet ACL assigns CPU priority to control EtherTypes. Qualifying a downstream GEM trap requires measuring whether it intercepts frames before the HG1 applies L34 forwarding. Hardware flow installation stays disabled across all three modes.

## Hardware forwarding

The HG1 kernel includes the RTL9602C L34/TC backend and diagnostics. The larger single-slot kernel region allows the reference networking performance optimization to remain enabled. The implementation retains upstream PPPoE session-ID handling and the WAN `/32` CPU route, and programs the live WAN MTU into NETIF rather than assuming 1500.

The RTL9602C route lookup has no verified way to restrict incoming packets to the Internet GEM. The optical receiver also installs multicast GEM 4095 and permits non-multicast frames. Until the switch can establish which GEM delivered a return packet before applying NAT, the HG1 keeps hardware lookup disabled. The read-only driver parameter `hg1_l34_ingress_isolated` reports this capability. Selecting hardware acceleration leaves eligible traffic on the Linux software flowtable. LuCI shows the reason after the policy is applied.

The backend can represent an untagged WAN or one 802.1Q VLAN with VID 1 through 4094. It checks each immediate lower device, the VLAN action and its priority. Provider tags, stacked tags, priority tags and non-default VLAN priority mappings use software. The same limit applies to IPoE and PPPoE. Direct bridge services keep their own forwarding policy.

For IPv4 PPPoE, the route must lead through a live PPP channel terminating on the WAN port, directly or through one 802.1Q device. The first flow and later flows must agree with that channel's session ID, access concentrator MAC and VLAN. The backend uses the PPPoE lower device's source MAC and the IPCP peer for its WAN tables. This keeps flows to several destinations on the same next hop even when the route uses `default dev pppoe-wan`. A change of session or concentrator requires retirement of the preceding edge before reprogramming. [Linux PPPoE forward path](https://github.com/torvalds/linux/blob/v6.18/drivers/net/ppp/pppoe.c#L929-L949)

If the address notifier cannot register, offload remains disabled. Removing a LAN or WAN address retires flows. A mode change requires both NICs down, flushes shared flow ownership and disables L34 lookup with readback. Table-reset bits must clear within 2 ms before lookup can be enabled. Even a failed first table write revokes the NETIF claim because a timed-out operation may have reached hardware. Return entries use the remote IP/port discriminator and `VALID=2` endpoint restriction instead of unrestricted full-cone NAPTR entries.

A failed GMAC reset leaves DMA memory owned until a confirmed MAC stop. The process-context optical mutex is released when recovery returns, while a separate pending state keeps GPON polling and activation paused. Retrying a refused offload withdrawal does not clear that pause or consume the saved Huawei QoS restore obligation. Only a subsequent successful MAC start resumes polling; a reset timeout that retains exposed rings blocks interface reopening until reboot. Ordinary interface shutdown continues to leave GMAC running for OMCI and the other network device.

Failed startup follows the same ownership rule. Fresh rings that were never published can be freed, and exposed rings require completion of the existing bounded CMD reset before release. A failed cleanup retains all mappings and records its reset error separately from the initial startup error. The diagnostic dump returns without reading rings or GMAC registers before startup or after an unconfirmed reset. This MAC completion contract does not establish physical PON pipeline retirement, SID reuse, or complete platform unbind and reboot teardown.

The remote discriminator is a 16-bit hardware hash, not an exact five-tuple.
Qualification on the ASIC still requires collision tests, reverse PPPoE decapsulation, firewall checks under load and a measured service isolation test. Emulation exercises the software forwarding path.

## Reverse-engineering evidence

The archived HG1 V26 kernel `/home/anyelo/kmod-build/vmlinux.bin` has SHA-256
`0a6653e78b44c12aa42c1e050b2444f390b8d1d9adeda81a576d2421f23e011d`.
Its exported remote-endpoint hash resolves to `0x80356a18`. Five instructions
perform `srl 16`, XOR with the port, XOR with the address, return, and mask
to 16 bits in the delay slot. The implementation and exhaustive port tests
use that hardware fact; no SDK function body is distributed here.

The prior HG1 register audit and the ODI reference independently identify
physical port isolation at `0x27000 + 4*(port/2)`, two 11-bit fields per word.
The four physical ports are 0/1 copper, 2 PON, 3 CPU. Bits 10:4 are CPU
extension ports. The existing reference comment describing a 5-bit index at
this address is inconsistent with those two sources; the HG1 helper uses
the recovered field layout and preserves the ten upper reserved bits.

VLAN controls are at `0x13008`: filter bit 0, preserve CFI/DEI bit 2,
classify priority VID0 as tagged bit 3, VID4095 selector bit 4. General tag
format at `0x2a000 + 4*port` is two bits, value 1 means keep format.
IPv4/IPv6 multicast egress at `0x2a010` / `0x2a014` uses value 3 to follow
the general mode. These are offsets within the RTL9602C switch window,
not portable register addresses for Airoha or Galachip hardware.

## Transparent VLAN policy

`hg1.main.mode=passthrough` bridges `eth0` and `gpon0` with VLAN filtering
and multicast snooping disabled. It disables the HG1's WAN session and
DHCP/RA services. The downstream router is responsible for PPPoE/DHCP.
The HG1 management address remains on the bridge; a dedicated nftables
bridge input chain blocks local management access arriving from GPON.
That chain does not reject frames forwarded from GPON to Ethernet.

The WAN and WAN6 interface sections are disabled while passthrough is active,
not merely marked `auto=0`. Netifd otherwise retains the previous PPPoE VLAN
device, which can consume its service VID before the bridge sees it. The saved
WAN device, protocol and credentials remain in UCI and are enabled again on
return to router mode. The system test checks the old VLAN device is absent,
passes every tag case, and then restores the saved PPPoE connection.

The driver admits every VID, including the internal VID1/VID4025 cases;
uses keep-format egress; retains PCP/DEI; bypasses the normal multicast
untagging helper; and routes ordinary PON/copper lookup traffic through the
CPU bridge using port isolation. There is no per-VLAN interface list and
no configured tag translation. QinQ is transported as Ethernet payload.
The mode refuses L34 NAT installation. HG1 router mode also isolates PON
from ordinary LAN L2 forwarding so a service VID1 frame cannot bypass NAT.
The interaction of that isolation with L34 routed egress needs physical tests.

Transparent mode disables learning, makes unknown unicast from copper/PON
trap to CPU, and flushes old static/dynamic unicast addresses on all four
ports. Port isolation without this flush can drop a learned destination
instead of passing it to the Linux bridge. The original learning, source
and limit actions and flush selectors are saved and restored when leaving
passthrough. Automatic link-down flushing is disabled during passthrough.
Controlled fields are read back and each flush has a 20 ms completion bound;
these checks do not prove packet forwarding or purge multicast table entries.
The actual transition is tested with ignored writes and stuck completion in
a host MMIO model. VLAN-table errors at VID0 are distinct from success.

The V26 evidence lock identifies flush control at `0x8012bc70` (292 bytes),
completion at `0x8012dcfc` (256 bytes), and the configured unicast flush at
`0x8012def8` (636 bytes). The control is switch `0x17024`, port mode bits2:1=0,
dynamic/static bits4:3=3; trigger bits0..3 at `0x17028` select physical ports.
Learning limits are two eleven-bit fields at `0x17008` / `0x1700c`.

Switching modes stops the network
before the kernel policy change, then restarts it.

This carries the Ethernet services the OLT delivers to this ONU's allocated
GEM ports. It does not obtain VLANs or GEM ports assigned to other ONUs.
Linux's reserved link-local bridge control handling still applies; this
feature is service-VLAN passthrough, not an optical bitstream repeater.
Switch ingress/egress, maximum tagged-frame size, multicast and GEM mapping
must be checked physically before advertising full ASIC transparency.

## Local validation

`test_datapath.py` builds actual flowcore source with host sanitizers and
as big-endian MIPS under QEMU using a minimal syscall harness. Standard
QEMU does not implement the target musl's Lexra LXC0 TLS instruction, so the
emulated test deliberately omits libc/TLS and does not claim to test their ABI. It covers all 65,536 remote ports for four
addresses, all nonzero PPPoE session IDs, NAPTR type/fields, WAN CPU self-route,
MTU, ambiguous-write cleanup and port-isolation packing. It does not emulate
the hardware tables or optics.

`network_lab.py` creates new mount, PID and network namespaces and verifies
their identity before modifying networking. Its PPPoE access concentrator
negotiates over VLAN20. Tests cover DHCP, private LAN routing/NAT, UDP, TCP
with a 128 KiB echo, MTU 1492, unsolicited WAN traffic and reconnection to a
new address. The bridge test compares 4,107 complete Ethernet frames per
direction: VID1–4094, PCP, DEI, priority VID0, QinQ and untagged frames.

The host WSL kernel lacks `CONFIG_NF_TABLES_BRIDGE`, so the actual management
guard test is reported as not run there. The target image includes the nft
bridge module. A missing host facility is not counted as a passing test.
Those results describe the host Linux stack. The separate
[QEMU system lab](QEMU.md) runs the actual target userspace on a Malta control
kernel and tests its nft bridge guard; it still does not exercise the ASIC.

## Outstanding qualification

The optical runtime is implemented, but actual power, polarity, timing and independently effective transmit inhibition remain unqualified. The cold sequence can disable TXDIS pin control, so GPIO readback is insufficient evidence. No HG1 O5/OMCI or physical Internet access is claimed. Configuration now uses JFFS2 with a checked RAM fallback, as described in the current installation guide.

Hardware tests must subsequently compare CPU forwarding, software offload
and L34 forwarding using actual LAN/WAN endpoints, packet captures and
`/proc/flowdump` hit deltas; test PPP redial and both traffic directions;
probe remote-hash collisions, stale sessions and table exhaustion; and
repeat all tag cases on the physical Ethernet and GPON interfaces.
