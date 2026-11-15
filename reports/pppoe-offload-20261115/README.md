# PPPoE route validation for L34

The RTL9602C backend checks the live PPPoE channel when it installs a flow. Linux supplies the session ID and access concentrator MAC through its forward-path API. The route must resolve to the WAN port directly or through one 802.1Q interface. The flow's requested session, destination MAC and VLAN must agree with the live path. The WAN table uses the Ethernet address of the PPPoE lower interface. [Linux PPPoE path implementation](https://github.com/torvalds/linux/blob/v6.18/drivers/net/ppp/pppoe.c#L929-L949) · [Linux flowtable PPPoE and VLAN actions](https://github.com/torvalds/linux/blob/v6.18/net/netfilter/nf_flow_table_offload.c#L584-L632)

With a direct default route, the previous resolver used the final destination as its IPv4 next hop. A second destination could then appear to require a different hardware next hop despite sharing the first flow's session and concentrator. The resolver now takes the negotiated peer from the PPP netdevice's IPv4 address record. Ethernet IPoE still keeps separate next hops for separate on-link peers. The L34 adapter can retire and replace a PPPoE configuration when the access concentrator changes with the same local address. A retained flow owner prevents reprogramming. [Datapath guide](../../overlay/tools/tenda-hg1/DATAPATH.md)

The native and big-endian MIPS route fixtures check both untagged and 802.1Q sessions, a distinct VLAN source MAC, two destinations on one direct route, a stale session, a stale MAC and ordinary Ethernet next hops. The preceding resolver reproduced the two-destination failure under the same fixture. The full component suite passed 180 tests. [Component results](components.json)

The firmware uses OpenWrt SNAPSHOT `r0-17e9e83` and Linux 6.18.63. The prepared source matched 1,109 hashed build inputs. All 115 runtime APKs verified against the key in the actual SquashFS. A byte-level rehearsal preserved the protected NOR prefix and recovered both original firmware banks exactly. [Build record](openwrt-build.json) · [Source reconstruction](source-reconstruction.json) · [Signed packages](signed-packages.json) · [Migration rehearsal](migration-rehearsal.json) · [Instructions for this image](stock-uboot-install.txt)

The SquashFS passed six startup and persistence checks on the Malta control kernel. The exact board kernel reached the available emulators' platform limits. The Malta load overlaps its PROM and the target initialization needs RTL9602C MMIO absent from MIPSsim. [Control boot](qemu-rootfs.json) · [Board kernel attempts](qemu-exact-kernel.json)

Original U-Boot verified the migration image in RAM. The physical HG1 then booted the exact SquashFS with a diagnostic kernel compiled from the new PPPoE sources and with NOR writes disabled. It reached O1 in three generic and Huawei profile starts with fibre disconnected. Optical event and DDMI counters advanced in every run. The L34 master remained clear at each check. Ethernet and authenticated LuCI stayed available, and the saved configuration and all 8 MiB of NOR matched the initial records. [U-Boot transfer](migration-tftp.json) · [Diagnostic kernel](ram-kernel.json) · [Physical results](physical-profiles.json)

The separate Malta module links the production `gpon_edge.c` and exposes a read-only proc file. Build it as an external module against the exact Malta control kernel used for the network lab. With `qemu-edge-probe.c` copied to `edge_probe.c`, the following Kbuild entries link the fixture and the prepared driver source.

```makefile
obj-m := hg1_pppoe_probe.o
hg1_pppoe_probe-y := edge_probe.o gpon_edge.o
```

Reading `/proc/hg1_pppoe_probe` inside the guest checks the real PPP and VLAN path while the lab's access concentrator is connected. The fixture expects VLAN 20, a PPP MTU of 1492, and the test addresses and peer from the network lab. Each read checks two destinations and rejects deliberately stale flow actions. [Probe source](qemu-edge-probe.c) · [Compiled object records](test-kernel-objects.json)

The complete run passed 27 network checks on the exact SquashFS. The probe read session 33 on VLAN 20, then resolved the same IPCP peer for both destinations after the default route changed to a direct PPP route. After a redial it read session 65 and rejected a request for session 33. The remaining checks exercised routed NAT, reconnect, passthrough of all service VLAN IDs and bidirectional QinQ translation. The first fixture stopped after a successful probe because module unloading was disabled. The next passed all three probe cases and stopped when it could not locate the VLAN test helper. The final fixture read the probe through procfs and used the existing helper from the prepared tree. [Full network results](qemu-network.json)

The next hardware qualification requires an active GPON service. It must verify O5, managed-entity exchanges with the OLT, packets through the RTL9602C in both directions, and restoration of software forwarding through a PPP redial. Persistence on the device's NOR requires an installed boot.
