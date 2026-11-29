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
