# PPPoE half-bridge forwarding on the HG1

## Copper bench

A Windows PC was connected directly to the HG1 over Gigabit Ethernet and COM8. The PC sent client traffic on VLAN 3901 and access-concentrator traffic on VLAN 3902. The fixture used a fixed PPPoE session, one IPv4 UDP flow and addresses reserved for documentation. The HG1 booted a signed RAM image through its original loader. Its optical driver was absent and IPv4 forwarding in Linux was disabled.

With the linked Realtek L34 entries installed, the capture contained four complete upload frames and four complete download frames. Upload frames carried the PPPoE session header and download frames left the client VLAN without that header. The client IPv4 address and UDP port were preserved in each direction. The checks also covered the tags, the IPv4 hop count, the checksums and the payload. The ASIC reported a hit. Each direction delivered zero frames before installation and again after removal. The wrong PPPoE session also delivered zero frames. [Unfiltered receipt](unfiltered.json)

## Ownership checks

The initial entry accepted traffic from an alternate Ethernet source using the authorized address and transport tuple. The MAC prefix rules blocked the ordinary alternate source, but one single-bit MAC change still passed. Adding IPv4 checks and reordering the MAC rules blocked all 47 alternate unicast MACs. A single-bit change at the top of the IPv4 source address still passed both the prefix and independent-bit versions when its rule occupied the final programmed row. The first range-comparator trial also put its address rule last and every alternate IPv4 address in the test passed. [MAC prefix](mac-prefix.json) · [Address prefixes](address-prefix.json) · [Independent bits](bit-guard.json) · [Range comparator in the final row](range-guard.json)

Moving the IPv4 high-bit check to the first row and repeating a MAC rule in the final row closed the observed gap. The capture at the PC recorded every test transmission. None of 47 alternate source MACs, 31 alternate unicast IPv4 addresses or the three repeated cases reached the PPPoE side. The repeated cases changed the MAC, the IP address, or both. The authorized upload passed again after the negative controls. These results establish that the bench guard works with the tested ordering. The cause of the earlier last-row behavior remains unconfirmed. [Ordered bit checks](ordered-bit-guard.json)

With the range-comparator rule moved to the first row, the switch blocked all tested alternate sources and also blocked the authorized upload. Download still passed. The independent source-bit rules with the verified ordering are the version retained in the bench. [Range comparator in the first row](ordered-range-guard.json)

## Ethernet throughput

The same signed kernel forwarded UDP bursts with 1,464 bytes of application payload per frame. A Windows sender attempted rates from 250 to 935 Mbit/s in each direction, pacing each burst for a nominal three seconds. A separate filtered capture counted unique sequence numbers and checked the VLAN, PPPoE header where present, addresses, ports, IPv4 checksum and hop count of the received datagrams. It also sampled UDP checksums. The rates below are receiver payload rates over the elapsed burst. The two directions ran separately with Linux forwarding disabled.

The highest lossless rates observed were **750.3 Mbit/s upstream** and **760.9 Mbit/s downstream**. The corresponding bursts delivered all 239,497 and 239,497 packets in 3.739 and 3.686 seconds. The capture reported zero drops in both runs.

After removal of the paired L34 entries, the repeated bursts at a target of 100 Mbit/s produced zero returned packets in either direction. The tested Gigabit adapter supplied both endpoints. Its offered rate plateaued below the highest requested rates, so these figures establish a sustained rate for the measured bursts and leave the ASIC ceiling undetermined. [Throughput receipt](throughput.json)

Build the Windows rate helper from [HalfBridgeWireRate.cs](../../tools/half_bridge_asic/HalfBridgeWireRate.cs) with the 64-bit C# compiler and its `/unsafe /optimize+ /platform:x64` flags. Put the executable beside the Python runner and enable its `--throughput` option for the matching RAM image.

## Device state and scope

The RAM kernel exposed seven read-only NOR regions. Six protected region digests matched their pretrial values after the HG1 returned to its installed firmware. The saved WAN protocol was `none`. The RAM tool installs one disposable entry, disables lookup before cleanup, and releases its paired flow reservations. [Build and runner](../../tools/half_bridge_asic)

This bench qualifies one fixed IPv4 UDP tuple on copper. A deployable half bridge still needs to bind the guard and ASIC entries to the active PPPoE session and DHCP client, retire them when the handoff changes, and verify that downstream packets can reach L34 only from the provisioned Internet GEM. The latter needs a GPON test on a subscriber line or laboratory OLT. The installed firmware keeps half-bridge hardware acceleration disabled. The copper throughput figures describe the fixed bench flow. Live half-bridge throughput over GPON remains unmeasured.
