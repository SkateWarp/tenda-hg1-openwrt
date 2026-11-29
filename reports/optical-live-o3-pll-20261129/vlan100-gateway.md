# VLAN 100 IPv4 gateway test

An HG1 running r18 in RAM established a PPPoE Internet session over GPON VLAN 100 and routed IPv4 traffic between the Ethernet LAN and that session. This test used manual service selection and software NAT.

## Service selection

In managed mode, the local OMCI model had no named Ethernet UNI associated with this service. The driver reported both data and receive admission closed and exposed zero admitted downstream bindings. The VLAN filtering objects were present. Those objects describe filtering and do not, by themselves, identify the Ethernet endpoint for a service.

Selecting VLAN 100 in manual mode opened both admission gates. The driver then exposed six downstream bindings. The transmit lookup returned no dedicated service flow for VLAN 100, so the WAN classifier used its normal fallback. PPPoE discovery succeeded. The VLAN census recorded tagged traffic on VLAN 100 in both directions.

## PPPoE and IPv4 forwarding

The PPP session completed IPCP, the PPP interface came up, and the HG1 installed its IPv4 default route through it. An Internet echo request from the HG1 received a reply. Fibre status remained at O5 with the loss counter at zero during the recorded checks.

On the physical Ethernet LAN, the Windows PC obtained a lease by DHCP and received four echo replies from the HG1's LAN gateway. On the HG1, the forward rules counted 26 packets from Ethernet to PPP and 28 packets of established or related traffic from PPP back to Ethernet. Seven packets matched the software masquerade rule. These measurements establish that the running HG1 translated outbound LAN traffic and forwarded replies to Ethernet.

The Windows PC then bound its Internet tests to its leased Ethernet address. All four Internet echo requests received replies in 33 to 35 ms, averaging 34 ms. An HTTPS HEAD request bound to the same address returned HTTP 200. Both tests traversed the HG1's IPv4 software NAT gateway. Hardware NAT, IPv6 and PPPoE half-bridge operation each require a separate physical test.

## Upstream rate

On the same VLAN 100 session, the user measured approximately 80 Mb/s downstream and 10 Mb/s upstream. The upstream GEM port referenced an OLT-provisioned ME 280 traffic descriptor with both the committed information rate (CIR) and peak information rate (PIR) set to 1,342,177 bytes/s. Two independent reads of the corresponding physical transmit queue returned 1342 for both rate fields. For this value the RTL9602C encoding is `(1342 + 1) × 8 kbit/s`, giving a local peak of **10.744 Mb/s**. The ONU stayed in O5 with LOS clear and zero recorded O5 losses.

This queue setting accounts for an upload result near 10 Mb/s. The OLT also schedules upstream grants, and this test did not measure a separate limit there. The historical vendor-firmware workaround changed several ME 280 instances together. Its records contain no isolated before-and-after speed test. The r18 observation links the active service to its provisioned descriptor and confirms the resulting rate on its hardware queue.

## Comparison with the 2026 Tenda firmware

The owner supplied a dump from the HG1 running the 2026 Tenda firmware with a newer OMCC version. The visible peak rates were **167,772,125 bytes/s**, equivalent to 1,342.177 Mb/s. The corresponding OpenWrt MIB value was 1,342,177 bytes/s. The ratio is exactly 125, the number of bytes per second in one decimal kilobit per second. The stock dump contains descriptor rows but does not show which descriptor its Internet GEM used. The owner's service plan is 400 Mb/s downstream and 200 Mb/s upstream.

Inspection of the Tenda V26 binary found that its baseline Create and Set handlers decode 32-bit attributes in network byte order. Its ME 280 dump prints the stored integer directly. An isolated test passed both integers through the OpenWrt baseline Create, Set and Get handlers and through the queue conversion on native Linux and big-endian MIPS. The hardware observed on the live HG1 agreed with the lower MIB value.

The running r18 ONU reported OMCC version `0x80`. In the management trace the OLT requested ONU2-G attribute 2, the ONU generated a matching response, and the first traffic descriptor Create followed 2.884 seconds later. The trace retained headers and masks. It did not retain the descriptor bytes. A separate historical stock capture recorded version `0xb0` and ONU-G traffic management option 2. Its timestamp has not been tied to the higher-rate dump. The ordering makes OMCC version worth investigating, but cannot establish that the OLT selected a rate based on that version. G.988 assigns `0xb0` to support for both baseline and extended messages. The r18 responder serves baseline messages. [ITU-T G.988, clauses 9.1.2 and 9.2.12](https://www.itu.int/rec/T-REC-G.988-202505-I!Amd2/en)
