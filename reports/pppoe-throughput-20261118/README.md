# Routed PPPoE throughput on the Tenda HG1

On 18 November 2026 a physical HG1 running OpenWrt from RAM terminated a PPPoE session and translated IPv4 addresses over its Ethernet port. With one TCP connection, hardware NAT delivered a median 387.7 Mbit/s upstream and 426.1 Mbit/s downstream. Software NAT delivered 135.8 and 152.2 Mbit/s. The PC was the access concentrator and the LAN client. The optical port had no fibre attached.

## TCP application throughput

The upload direction goes from the LAN client to the server behind the concentrator. Each direction ran separately. iperf3 3.22 reported the bytes accepted by the receiving application over 15 measured seconds. Single-stream runs omitted four seconds of setup and warm-up. Each entry in the middle column is one completed run, in execution order. All rates are decimal Mbit/s.

| NAT path | Direction | Receiver rates in three runs | Median | Median HG1 CPU busy |
| --- | --- | ---: | ---: | ---: |
| CPU | Upload | 133.7, 135.9, 135.8 | 135.8 | 100% |
| CPU | Download | 95.7, 152.2, 153.7 | 152.2 | 100% |
| ASIC | Upload | 382.4, 387.7, 388.8 | 387.7 | 0.31% |
| ASIC | Download | 426.1, 427.9, 423.8 | 426.1 | 0.24% |

CPU utilization came from two readings of the router’s kernel CPU counters inside the timed interval. The first software download completed at 95.7 Mbit/s and included four receiver intervals with zero bytes. The other two software downloads reached 152.2 and 153.7 Mbit/s. On a separate, interrupted upload, Npcap reported that the Windows network interface disappeared. That upload was repeated after the interface recovered. The cause of the four empty intervals in the completed download remains undetermined.

The sender reported zero retransmissions in all six single-stream ASIC runs. A second test used four concurrent TCP connections with five seconds of warm-up and 15 measured seconds in each direction. The aggregate rates were 386.7 Mbit/s upstream and 434.1 Mbit/s downstream. The sender counted 195 retransmissions upstream and zero downstream. On a later RAM boot a separate seven-second single-stream upload reached 412.2 Mbit/s. The table uses the three runs of equal duration in each condition.

## Hardware forwarding and the test host

The PC placed its LAN endpoint on VLAN 3901 and its PPPoE concentrator on VLAN 3902. The endpoints occupied separate Linux network namespaces and used the same physical 1 Gbit/s full-duplex Ethernet adapter. The HG1 routed traffic between the two VLANs with a negotiated PPP MTU of 1492. The server at 203.0.113.7 observed the translated source address 198.51.100.2. Software tests disabled the ASIC lookup and counted forwarded packets in Linux. In accelerated tests, the RAM diagnostic installed the measured TCP tuples in the ASIC and then blocked both directions of those tuples in the Linux forwarding chain. We read back the linked inbound and outbound address-translation entries and observed activity for every TCP data connection during its measured interval.

The live TCP endpoints exchanged traffic through a WSL-to-Windows relay. A host-only veth control with the same MTU reached 5.65–5.68 Gbit/s. The control bypasses the physical adapter and the Windows relay. A separate attempt to measure the full Windows turnaround stalled. The contribution of the complete relay to TCP goodput remains unquantified.

A second experiment sent sequence-numbered frames directly from the Windows adapter and counted translated frames on their return from the HG1. Four senders each requested 200 Mbit/s. We measured their common elapsed time, counted each received sequence once and used the 1,452 payload bytes per frame to compute the rate. These open-loop frames carried TCP headers without a live TCP session or congestion control. The receiver checked the translated addresses, ports, VLAN and PPPoE encapsulation as applicable, hop count, IPv4 header checksum and packet sequence. It sampled TCP checksums.

| Direction | PC offered, Mbit/s | HG1 output observed, Mbit/s | Unique frames received / sent | Elapsed |
| --- | ---: | ---: | ---: | ---: |
| Upload | 788.858 | 788.812 | 206,608 / 206,608 | 3.042 s |
| Download | 781.291 | 781.284 | 206,608 / 206,608 | 3.072 s |

These were the highest measured lossless payload rates. The capture handles reported zero drops and the receiver detected zero duplicates or invalid packets in these runs. In two further four-flow trials requesting 928 Mbit/s, the host delivered about 784 Mbit/s upstream and 779 Mbit/s downstream. Every transmitted test frame returned. With hardware lookup disabled and the same Linux forwarding rules still dropping the test traffic, zero of 12,913 frames crossed in each direction. We repeated that disabled control on two RAM boots.

The sender initially used 32-frame transmit batches and reached about 565 Mbit/s in each direction. Batching 256 frames raised the observed forwarding rate. A separate transmit-only check on an unused VLAN reached 849 Mbit/s with four emitters. The test host did not establish a maximum forwarding rate for the HG1. One experimental port-specific capture filter matched zero packets. A same-boot comparison at 100 Mbit/s captured all 25,826 packets using a MAC-address filter and validated the ports after capture. All reported frame rates use this latter capture method.

## Firmware and end state

The diagnostic used Linux 6.18.63 from the project’s pinned OpenWrt base, revision `17e9e8348e529798e09430a290796ec37ebb1290`. The RAM kernel image had SHA-256 `644704cc5434001d675e454a5804d7f6ed5eaeccacee86abc1d07e4cee073b3c`. Adding each hardware flow explicitly allowed the test to exercise forwarding and translation. Automatic flow admission in a production image, optical throughput, GEM-specific classification and the ISP connection remain unmeasured. [Previous Ethernet test and diagnostic patch](https://github.com/SkateWarp/tenda-hg1-openwrt/tree/a3fb9415e1740fde9fc937e61c46f9d1ceee8c0f/reports/ethernet-pppoe-20261118)

After the tests we removed the temporary VLANs and PPP session, disabled IPv4 forwarding and the hardware lookup, and confirmed zero remaining hardware reservations. All seven NOR partitions, covering 8,388,608 bytes, retained their SHA-256 digests across the three RAM boots. The HG1 remained in the RAM diagnostic with Ethernet management available and the optical module unloaded. The local evidence archive contains the receiver records, driver snapshots, capture counts and partition checks. The accompanying data file retains every formal TCP run, the four-stream checks and the direct frame trials. [Measurements](results.json)
