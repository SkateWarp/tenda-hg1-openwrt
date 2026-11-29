# Upstream VLAN lookup on routed PPPoE

During a software-routed PPPoE test on the HG1, downloads reached 73 Mbit/s and uploads reached 86.35 Mbit/s. Software interrupts accounted for 98.1% and 94.8% of CPU time in the respective samples. The link used VLAN 100 over the primary Internet GEM. These measurements identify CPU saturation in this configuration. They do not identify an individual function or establish a hardware forwarding limit.

## WAN transmit path

When the GMAC uses the manual WAN flow selector, `luna_wan_tx_flow()` checks whether the packet's outer VLAN has an auxiliary flow. A miss falls back to the primary data or control flow. The earlier driver read all 64 auxiliary slots for a miss, even when the list was empty. The wire-policy selection path uses separate logic. The field sample establishes manual mode but does not record a per-packet branch count.

The driver now ends the lookup at the first zero. Publishing fills the table from the front and clears the tail from the back. Removing an individual owner writes a nonzero marker with an invalid VID and a zero flow. This lets a reader continue to a later owner during retirement. The change uses the existing table and leaves its 64-entry capacity intact.

## MIPS measurements

The benchmark extracts `luna_gpon_svc_flow()` from each prepared driver and builds both with the OpenWrt MIPS compiler at `-Os`. One executable counts volatile reads. Another runs under single-step QEMU with the trace filtered to program counters inside the function. The reference uses its original zero retirement marker. The candidate uses its nonzero marker. The block counts describe emulator execution, and cannot be converted to CPU cycles or throughput on the HG1.

| Lookup | Reference reads | Candidate reads | Reference QEMU blocks | Candidate QEMU blocks |
| --- | ---: | ---: | ---: | ---: |
| Empty table, primary fallback | 64 | 1 | 519 | 12 |
| Four auxiliary services, primary fallback | 64 | 5 | 523 | 48 |
| First auxiliary service matches | 1 | 1 | 14 | 14 |
| Match after a retired slot | 2 | 2 | 22 | 23 |
| Miss after a retired slot and a live entry | 64 | 3 | 520 | 30 |
| Last entry of a full table matches | 64 | 64 | 581 | 581 |
| Full table, primary fallback | 64 | 64 | 583 | 583 |

Run the benchmark with two prepared source trees and the matching OpenWrt cross-compiler.

```sh
python3 tools/benchmark_wan_lookup.py "$reference/luna_gpon.c" "$candidate/luna_gpon.c" --cc "$cross_gcc"
```

The native and big-endian MIPS fixtures exercise the production lookup and publication code, including the intermediate state after each store, duplicate VLAN owners, withdrawal, full tables, QinQ and PPPoE control and data traffic. The service pool suite passed 2,323 fault and recovery cases. The ingress, OMCI packet adapter, upstream meter and OMCI packet interpreter regressions also passed. Matched target builds produced a 390,920-byte control module and a 390,936-byte candidate with the same 170 imports and kernel version magic.

## Remaining costs

The current GMAC receive path allocates a replacement page and maps 2,048 bytes for DMA. Its NAPI path passes frames to GRO and the timer path uses `netif_rx()`. The driver copies up to 48 bytes of a received frame into a diagnostic buffer. On transmit, the RTL9602C driver can poll the GO bit up to 100 times per submission. A hardware measurement would need the actual poll count and receive packet rate in each direction to determine their contribution.

The ODI OSS NIC also allocates a replacement receive buffer and manages its DMA mapping per packet. A related RTL9607C SDK configuration enables buffer recycling and its receive driver has a GRO path. That source describes another board configuration. Applying its cache handling directly to this HG1 would require separate DMA and buffer ownership validation.

The lookup change has been measured offline. An on-device A/B test would need the same WAN interface, service configuration, packet sizes and direction, with packet rates and software interrupt time recorded alongside throughput.
