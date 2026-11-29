# Two customer VLANs on one provider tag

A single PPPoE gateway bridged customer VLANs 401 and 402 while routing Internet traffic on VLAN 100. Both bridged services shared the provider’s outer 802.1ad tag with VID 801. The real MIPS guest removed the provider tag downstream and added it upstream. Across the two directions, the Ethernet peers received all 64 expected frames byte for byte, with zero missing, duplicated or unexpected frames. [Test receipt](receipt.json)

## Forwarding policy

The published full image ran in router mode with `omci_policy=manual` and software forwarding. Its direct bridge list contained VIDs 401 and 402. Four enabled UCI `vlan_rule` sections supplied the transforms below. The guest rendered and installed the rules with its shipped `hg1-vlan` tool and used its normal `hg1-network` planner, netifd and firewall. The independent PPPoE session on VLAN 100 exchanged ICMP requests and replies before and after the Ethernet test.

| Direction | Match | Operation | Expected output |
| --- | --- | --- | --- |
| Downstream | Outer 802.1ad 801, inner 802.1Q 401 | `pop_outer` | 802.1Q 401 |
| Downstream | Outer 802.1ad 801, inner 802.1Q 402 | `pop_outer` | 802.1Q 402 |
| Upstream | Single 802.1Q 401 | `push_outer` | 802.1ad 801, 802.1Q 401 |
| Upstream | Single 802.1Q 402 | `push_outer` | 802.1ad 801, 802.1Q 402 |

For each customer VID the peers exercised all 16 combinations of the inner priority and drop eligibility bits. Each upstream frame received the configured outer priority 5 and a clear DEI. The downstream inputs also varied those outer bits. Exact comparison included the Ethernet addresses, tag fields, EtherType, sequence marker and payload.

## Isolation controls

The downstream ingress saw five additional frames. Each had an unselected sibling VID, a different outer VID, a different outer TPID, a different inner TPID or an extra third tag. The upstream ingress saw an unselected customer VID, the routed WAN VID, two unrelated stacked frames and an untagged frame. The receiver stayed open for a further two seconds after each burst, including these controls. None appeared on the opposite peer.

The test used the released SquashFS with a substitute Malta kernel, VirtIO Ethernet and two isolated namespaces. It verifies software translation and selected bridging. An HG1 on the provider line is still needed to associate the actual subscriber GEMs with the intended services and verify the OLT’s tag treatment and physical forwarding.

## Replaying the Ethernet probes

The packet program accepts `rx INTERFACE DIRECTION DIRECTORY` or `tx INTERFACE DIRECTION DIRECTORY`, with `down` or `up` as the direction. The two peers share a fresh results directory. For each direction, start the receiver, wait for its `.ready` file, then run the sender on the opposite peer. It sends numbered frames through a raw Ethernet socket. The receiver reconstructs an offloaded VLAN header when Linux supplies it separately and compares every received byte. The JSON output records missing and unexpected frames, including duplicates. [Frame generator and receiver](frames.py)
