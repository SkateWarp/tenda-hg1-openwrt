# Measuring delivery on an individual service VLAN

Run the observer while the service is in normal use. It counts which selected tags reach a Linux Ethernet interface in each direction during a short window. A VLAN listed by OMCI can remain quiet throughout the window. Conversely, software can see VLAN frames before a downstream device or application accepts them.

## Field use

The signed field archive contains the MIPS executable and its shell wrapper. Both run in RAM. Start the following from a root shell after placing the archive under `/tmp`. The two jobs observe the GPON Ethernet interface and subscriber Ethernet interface in parallel for ten seconds. This preserves the existing VLAN memberships, optical service and bridge configuration.

```sh
mkdir -p /tmp/service-vlan-observer
cd /tmp/service-vlan-observer || exit 1
tar xzf /tmp/service-vlan-observer-mips.tar.gz
sh observe-service-vlans.sh gpon0 10 69 100 200 300 400 > pon.txt &
p=$!
sh observe-service-vlans.sh eth0 10 69 100 200 300 400 > ethernet.txt &
e=$!
wait "$p"
pon_status=$?
wait "$e"
ethernet_status=$?
printf 'gpon0 status=%s eth0 status=%s\n' "$pon_status" "$ethernet_status"
cat pon.txt ethernet.txt
```

Each invocation accepts one to eight distinct VIDs and a duration of one to sixty seconds. `ready=1` identifies the interface, ifindex and requested duration. Compare its rows only for the portion where the two windows overlap. Socket setup and the before/after inventory can introduce a slight time difference. Use the original interface names when available or substitute the Ethernet netdevices used by the running configuration. Running the reader directly omits the inventory.

| Field | Interpretation |
| --- | --- |
| `census` | `provisioned` reports membership in the driver's current OMCI-derived set. Each `*_seen_since_reset` bit records whether the driver has observed the VID in that direction since the census was cleared. A change from zero to one is new evidence. An unchanged one cannot date a packet to this window. |
| `position=outer` or `inner` | `rx_frames` and `tx_frames` count matches on this Linux netdevice. On `gpon0`, RX means toward local networking and TX means toward the optical driver. On `eth0`, RX means from the Ethernet side and TX means toward it. The outer and inner rows can count the same QinQ frame. Counts for two VIDs cannot establish that one specific outer/inner pair carried every frame. |
| `position=untagged` | The observation point saw no supported tag header or kernel-side outer tag. Multiple services can share this bucket after VLAN removal. |
| `*_skb_bytes` and `*_aux_outer` | Bytes count Ethernet data visible in the kernel at this hook. The auxiliary count identifies frames whose outer tag is carried separately in kernel metadata. The byte value can therefore be four octets smaller than the submitted tagged frame. Hardware padding, checksums, GRO and GSO can also affect comparison with wire counters. |
| `logical` | These are cumulative RX and TX counters for each existing VLAN child of the selected parent. Compare before and after only when the interface name, ifindex and VID agree and counters are monotonic. A VLAN child or service netdevice is an attribution point only when configuration confirms the association. |
| `socket` and `observer` | A complete sample has an unchanged interface index and accounts for every filter match on both sockets, with zero socket drops. A partial sample or socket error can still contain positive observations. Repeat under lighter load if totals matter. |
| `gpon_vlan_check` | The existing checker compares the driver's census against local WAN configuration. `findings` calls for inspection of those differences. The wrapper invokes its ordinary read-only entry point and prints only its outcome. |

Traffic admitted to the HG1 driver's receive path contributes to its census before software tag treatment. Transmit observations occur after tag treatment but before the final DMA handoff. Hardware-switched traffic can bypass Linux completely. A positive software TX observation alone cannot demonstrate a frame reached the fiber or the OLT. A zero can mean an idle service, an upstream filter, a rewrite, untagging, or an entirely hardware-forwarded path. Independently instrumented receiver counters or a controlled endpoint are required for delivery beyond that hook. Assigning VoIP, multicast or IPTV roles requires an operator or endpoint observation for that service.

The reader accepts 802.1Q, 802.1ad and the 0x9100 VLAN header. It opens one filtered socket for each tag position on the named interface and leaves promiscuous mode unchanged. The kernel filters return a one-to-nine byte classification index. The receive call requests zero bytes of frame data and omits the link-layer address from the returned socket address. No frame body or subscriber address is available to the reporting code. Frame processing still consumes CPU at high packet rates, so the tool is intended for short observations.

## Qualification

Two isolated, cold MIPS guests booted the sealed r22 full SquashFS with a substitute Malta kernel and VirtIO Ethernet. All synthetic frames were 96 octets. Both guests recorded the same VID 200 and QinQ results, with three additional received packets on their existing VID 200 VLAN child. One guest registered VID 69 at its virtual NIC and the other omitted it. The transmitting fixture and receiving code were identical in both guests. An independent native veth test saw the same counts as the admitted MIPS case.

| Observation | MIPS with VID 69 registered RX / TX | MIPS without VID 69 registered RX / TX |
| --- | --- | --- |
| Outer VID 69 | 7 / 2 | 0 / 2 |
| Outer VID 200 | 3 / 5 | 3 / 5 |
| Outer 400, inner 300 | 2 / 4 at both positions | 2 / 4 at both positions |
| Untagged | 2 / 3 | 2 / 3 |
| Selected, unsent VID 401 | 0 / 0 | 0 / 0 |

The fixture also submitted 20 frames on unselected VID 333 during each measured interval. Every matched socket packet was accounted for. Registering VID 69 in the guest changed which Linux RX evidence became visible, even with zero socket drops in both runs. This control demonstrates the boundary of the field measurement. GPON silicon, optical transmission, ISP provisioning and specific subscriber services require separate field observations. [Machine-readable results](qualification.json)

## Reproduction

From the repository root, select the pinned OpenWrt staging directory and use the target compiler for both binaries. Set `STAGING_DIR` to the build's staging directory and export it. The field executable depends on the image's musl loader, libc and libgcc. Only the lab uses the frame generator.

```sh
export STAGING_DIR
cc="$STAGING_DIR/toolchain-mips_mips32_gcc-14.3.0_musl/bin/mips-openwrt-linux-musl-gcc"
flags='-std=gnu11 -Os -mips32 -mtune=mips32 -mfix-rlx -mno-branch-likely -fno-schedule-insns2 -msoft-float -Wall -Wextra -Werror'
"$cc" $flags tools/vlan-delivery.c -o vlan-delivery
"$STAGING_DIR/host/bin/sstrip" -z vlan-delivery
"$cc" $flags reports/service-vlan-delivery/fixture.c -o fixture
```

Supply the sealed SquashFS and the known Malta test kernel to the runner. Its UDP endpoints bind only to loopback. Each output directory must be fresh. The machine-readable result includes both input hashes and the tested RAM size.

```sh
lab=reports/service-vlan-delivery/qemu_field_vlan.py
python3 "$lab" --kernel "$KERNEL" --rootfs "$ROOTFS" --reader ./vlan-delivery --sender ./fixture --output "$OUT/admitted"
python3 "$lab" --kernel "$KERNEL" --rootfs "$ROOTFS" --reader ./vlan-delivery --sender ./fixture --output "$OUT/filtered" --omit-vid69-membership
```
