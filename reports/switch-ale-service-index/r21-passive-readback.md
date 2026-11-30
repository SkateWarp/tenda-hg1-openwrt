# Passive switch readback on a physical HG1

On 30 November 2026 the signed-source RAM observer ran on an HG1 with its installed r21 Linux 6.18.63 kernel. The fibre was connected, the ONU was in O5 and the WAN protocol was set to `none`. The operator sampled the proc reader five times at one-second intervals. The observer module matched the 3,820-byte offline build, SHA-256 `1c8c264e1593c563568934978b33fd6690d00fed139ba24e025d5e65154ca79e`. [Observer source](https://github.com/SkateWarp/tenda-hg1-openwrt/blob/ee54405b334fd0d6945b662edc320d91118187a8/tools/ale_capture_ram/hg1_ale_observe.c) · [Build receipt](passive-service-qualification.json)

| Sample | Input length | Result length | Input PON index | Result destination mask | Forwarding reason | L3/L4 translation flag |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 1514 | 1514 | 2 | 192 | 0 | 0 |
| 2 | 1514 | 1514 | 2 | 192 | 0 | 0 |
| 3 | 1041 | 1041 | 2 | 192 | 0 | 0 |
| 4 | 1514 | 1514 | 2 | 192 | 0 | 0 |
| 5 | 1514 | 1514 | 2 | 192 | 0 | 0 |

All five samples had stable, valid parser input, a clear command bit and continuous capture mode. Both the input and result headers reported ingress port 2. The destination is a separate result field, recorded as the raw bit mask 192 (`0xc0`). Before and after sampling, the driver reported ONU state 5, no LOS, zero accumulated O5 losses and no initialization error. The kernel was built without module unloading. The observer stayed idle in RAM after the reads and will leave memory at reboot. The receipt contains the original proc lines and endpoint health readings. [Field receipt](r21-passive-hardware.json)

The physical switch exposed the metadata and the input and result lengths both changed during the observation. The traffic was spontaneous. The trial recorded neither the individual ingress frames nor an independently current assignment linking index 2 to a particular GEM port or VLAN. Header lengths agreeing within a sample therefore cannot establish that both headers came from the same frame. The translation flag stayed clear throughout and the WAN protocol did not establish a PPPoE session. This trial records neither a routed ASIC hit nor downstream service classification before NAT. An independently accounted input, service ownership and egress observation are still required. [Test controls and limits](passive-service.md)
