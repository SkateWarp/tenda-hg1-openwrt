# VLAN 100 IPv4 gateway test

An HG1 running r18 in RAM established a PPPoE Internet session over GPON VLAN 100 and routed IPv4 traffic between the Ethernet LAN and that session. This test used manual service selection and software NAT.

## Service selection

In managed mode, the local OMCI model had no named Ethernet UNI associated with this service. The driver reported both data and receive admission closed and exposed zero admitted downstream bindings. The VLAN filtering objects were present. Those objects describe filtering and do not, by themselves, identify the Ethernet endpoint for a service.

Selecting VLAN 100 in manual mode opened both admission gates. The driver then exposed six downstream bindings. The transmit lookup returned no dedicated service flow for VLAN 100, so the WAN classifier used its normal fallback. PPPoE discovery succeeded. The VLAN census recorded tagged traffic on VLAN 100 in both directions.

## PPPoE and IPv4 forwarding

The PPP session completed IPCP, the PPP interface came up, and the HG1 installed its IPv4 default route through it. An Internet echo request from the HG1 received a reply. Fibre status remained at O5 with the loss counter at zero during the recorded checks.

On the physical Ethernet LAN, the Windows PC obtained a lease by DHCP and received four echo replies from the HG1's LAN gateway. On the HG1, the forward rules counted 26 packets from Ethernet to PPP and 28 packets of established or related traffic from PPP back to Ethernet. Seven packets matched the software masquerade rule. These measurements establish that the running HG1 translated outbound LAN traffic and forwarded replies to Ethernet.

The Windows PC then bound its Internet tests to its leased Ethernet address. All four Internet echo requests received replies in 33 to 35 ms, averaging 34 ms. An HTTPS GET bound to the same address returned HTTP 200. Both tests traversed the HG1's IPv4 software NAT gateway. Hardware NAT, IPv6 and PPPoE half-bridge operation each require a separate physical test.

## Upstream rate

On the same VLAN 100 session, the user measured approximately 80 Mb/s downstream and 10 Mb/s upstream. The upstream GEM port referenced an OLT-provisioned ME 280 traffic descriptor with both the committed information rate (CIR) and peak information rate (PIR) set to 1,342,177 bytes/s. Two independent reads of the corresponding physical transmit queue returned 1342 for both rate fields. For this value the RTL9602C encoding is `(1342 + 1) × 8 kbit/s`, giving a local peak of **10.744 Mb/s**. The ONU stayed in O5 with LOS clear and zero recorded O5 losses.

This queue setting accounts for an upload result near 10 Mb/s. The OLT also schedules upstream grants, and this test did not measure a separate limit there. The historical vendor-firmware workaround changed several ME 280 instances together. Its records contain no isolated before-and-after speed test. The r18 observation links the active service to its provisioned descriptor and confirms the resulting rate on its hardware queue.

## Comparison with the 2026 Tenda firmware

The owner supplied a dump from the HG1 running the 2026 Tenda firmware with a newer OMCC version. The visible peak rates were **167,772,125 bytes/s**, equivalent to 1,342.177 Mb/s. The corresponding OpenWrt MIB value was 1,342,177 bytes/s. The ratio is exactly 125, the number of bytes per second in one decimal kilobit per second. The stock dump contains descriptor rows but does not show which descriptor its Internet GEM used. The owner's service plan is 400 Mb/s downstream and 200 Mb/s upstream.

Inspection of the Tenda V26 binary found that its baseline Create and Set handlers decode 32-bit attributes in network byte order. Its ME 280 dump prints the stored integer directly. An isolated test passed both integers through the OpenWrt baseline Create, Set and Get handlers and through the queue conversion on native Linux and big-endian MIPS. The hardware observed on the live HG1 agreed with the lower MIB value.

The running r18 ONU reported OMCC version `0x80`. In the management trace the OLT requested ONU2-G attribute 2, the ONU generated a matching response, and the first traffic descriptor Create followed 2.884 seconds later. The trace retained headers and masks. It did not retain the descriptor bytes. A separate historical stock capture recorded version `0xb0` and ONU-G traffic management option 2. Its timestamp has not been tied to the higher-rate dump. The ordering makes OMCC version worth investigating, but cannot establish that the OLT selected a rate based on that version. G.988 assigns `0xb0` to support for both baseline and extended messages. The r18 responder serves baseline messages. [ITU-T G.988, clauses 9.1.2 and 9.2.12](https://www.itu.int/rec/T-REC-G.988-202505-I!Amd2/en)

In the owner's historical stock measurements, restarting with OMCC version `0x82` produced an empty extended VLAN tagging table (ME 171), forwarding operation `0x04` in ME 84 and a descriptor rate of 1,342,177 bytes/s. At `0x86`, `0x96` and `0xA0`, the owner recorded both Ethernet PPTP and VEIP associations in ME 171, forwarding operation `0x10` and 167,772,125 bytes/s. Those observations describe this subscriber's OLT and stock firmware.

## RAM trial with baseline OMCC version 0x86

The HG1 restarted from preinit recovery and loaded r18 from RAM. The test kept the owner's stored identity, selected service VLAN 100, advertised OMCC version `0x86` and disabled the compatibility option that acknowledges failed operations. A RAM mount held those settings. The installed firmware and saved optical configuration remained intact. The clean Linux restart was necessary because the optical driver's warm stop and restart had timed out while staging the existing identity.

A passive observer on the HG1 captured the OLT creating ME 280 instances 1 through 5. Every request carried a CIR and PIR of 167,772,125 bytes/s. The live management database reported OMCC version `0x86` and reproduced the captured rate. ME 171 had an Ethernet PPTP association and a VEIP association. ME 84 instance 3 listed VLAN 100 with forwarding operation `0x10`. The associated bridge port selected 802.1p mapper 1, whose eight priority pointers selected GEM interworking instance 1. It referenced GEM port network CTP 2, with wire GEM ID 261 and upstream traffic descriptor 1.

The HG1 reached O5, stayed registered through the reported test and recorded zero O5 losses. IPv4 PPPoE completed IPCP. The wired Windows PC obtained 192.168.1.100 by DHCP and the HG1 received an Internet echo reply through PPP. The owner measured approximately 70 Mb/s down and 80 Mb/s up, and reported that Windows had negotiated 1 Gb/s in both directions. The LAN forwarding rule counted 327,426,478 upstream bytes from the PC and the return rule counted 273,722,564 downstream bytes. Both WAN forward-drop rules counted zero packets. This was IPv4 software NAT. The test establishes an improvement over the previous approximately 10 Mb/s upload. The following run measured the CPU while forwarding the same service.

A read-only hardware check resolved the active VLAN 100 PPPoE path to GEM 261, upstream SID 1 and queue 32. Two independent reads returned 167772 in both the CIR and PIR rate fields. With the same encoding as the earlier queue, the new local peak is 1,342.184 Mb/s. That rate is a local shaper setting. The provider's upstream grants, the Ethernet interface and software forwarding can each limit achieved throughput.

## CPU during routed PPPoE

The Windows test ran again with the same RAM profile. The HG1 sampled its aggregate Linux CPU ticks and PPP interface byte counters about every two seconds. In seven download intervals the median PPP receive rate was 73.0 Mb/s, CPU use was 100%, and software interrupts consumed 98.1% of total CPU time. In eight upload intervals the median PPP transmit rate was 86.35 Mb/s, CPU use was 100%, and software interrupts consumed 94.8%. Across the 22 idle intervals, median CPU use was 8.7%. O5 held through the repeat with no recorded loss.

The forwarder exhausted the available CPU on this workload. Software interrupts account for most of that time. These aggregate Linux counters do not locate the cost within the Ethernet driver, the optical driver, PPP or netfilter. This run used the routed software path. It did not qualify hardware NAT on fibre. The PPP rates count interface bytes, while the user's speed-test application reports payload throughput.

Each recorded row contains the board uptime, eight cumulative CPU counters from /proc/stat and the cumulative PPP receive and transmit bytes. The analysis uses the time between actual samples. It includes download or upload intervals above 16 Mb/s when that direction carried more than twice the rate of the other direction. Idle intervals required both directions below 0.5 Mb/s. Busy time excludes idle and I/O wait. The rates and CPU percentages above are medians across the corresponding intervals. [Time series](vlan100-cpu-samples.csv)

## Software flow offload

A separate MIPS Malta test booted the full r21 HG1 root filesystem with 32 MiB of RAM. The virtual LAN client used a tagged PPPoE WAN and IPv4 NAT. With software acceleration selected, firewall4 installed a software flowtable. An established TCP connection carried a checked payload in each direction, and its conntrack entry showed the software offload flag. The emulated interfaces did not exercise the HG1 ASIC or the optical line.

On the physical HG1, a temporary Linux flowtable admitted established IPv4 TCP and UDP connections from the wired test PC through its existing VLAN 100 PPPoE session. It ran after the normal forwarding filter and used the Ethernet and GPON interfaces as ingress devices. The rule was installed in RAM. The ordinary NAT trial and the software-offload trial used the same r18 driver, OLT provisioning, service queue, PC and gigabit Ethernet link. The test server identity and workload transport mix were not recorded.

The user reported roughly 120 Mb/s in each direction with software flow offload enabled. Across six download intervals the Ethernet interface delivered a median of 122.36 Mb/s, and across six upload intervals it received a median of 124.49 Mb/s. CPU use reached 100% in both directions. Software interrupt time accounted for 90.46% of CPU time during download and 92.34% during upload. Linux recorded 43 to 45 software-offloaded connections from the test PC during download and 38 to 53 during upload. No hardware-offloaded connection from the PC was observed. O5 stayed up with zero recorded losses, and the active GPON hardware queue retained the same rate fields.

The Ethernet counters include traffic that the fast path delivers around the logical PPP receive interface. During download the latter counted only 0.05 Mb/s at the median, so a monitor attached solely to PPP would miss nearly all of the delivered traffic. During upload it counted 123.30 Mb/s. The CPU and flow counts are aggregate observations and do not identify which driver routine consumed the time. [On-device counters during software offload](vlan100-software-offload-samples.csv)

The test table was removed after the samples were taken. The original firewall table and PPP default route remained active. The final optical reading showed O5, clear LOS and zero recorded O5 losses.

## What the switch diagnostics can establish

The RTL9602C switch parser and its synthetic input header expose a seven-bit PON service index. The optical receiver separately maps the twelve-bit wire GEM Port-ID to an internal service. The switch's result header can report translation, the rewritten address and port, and the egress decision. A local switch test can therefore compare translation decisions for two synthetic service indices with the same packet headers. Directly supplying the index skips the optical receiver's mapping step.

The March 2026 stock HG1 diagnostic executable can read switch header snapshots. Its command tree omits the SDK's synthetic header injection commands. The local MAC loopback feeds packets back into the switch core, and the two GPON packet generator commands in this SDK revision have their hardware calls compiled out. None of those paths demonstrates end-to-end separation on incoming fibre. The HG1 retains software forwarding on GPON until the service check can be tied to an actual pre-translation decision. A test must establish that the protected flow translates on the allowed service, identify the guard's decision on the other service with fresh input and output observations, and restore the initial result. [Receive descriptor and binding evidence](../downstream-slot-evidence-20261122/README.md)
