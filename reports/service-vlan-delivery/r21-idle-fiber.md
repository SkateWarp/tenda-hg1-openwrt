# VLAN observation on the r21 subscriber line

The HG1 registered in O5 with its saved automatic OMCC profile. The WAN protocol was disabled. The provisioned VLAN list contained 69, 100, 200, 300 and 400. VLAN 320 was included as a comparison because it had appeared in an earlier field observation.

The passive observer sampled the GPON Ethernet interface and the subscriber Ethernet interface concurrently for 12 seconds. Both completed with zero socket drops. Neither interface reported tagged frames on the six selected VIDs or untagged frames during that window. Both interfaces subsequently reported carrier and administrative link up. The ONU remained in O5, with its O5-loss counter at zero.

In a separate eight-second Ethernet control, the HG1 sent three ICMP echo requests to its wired DHCP client and received three replies. The subscriber Ethernet observer recorded three untagged frames in each direction and no socket drops. This control verifies the observation point for management traffic. Bidirectional subscriber service on VLANs 69, 200, 300 and 400 still requires traffic from the corresponding services. [Aggregate field counters](r21-idle-fiber.json)
