# Single-session laboratory AC failure during VLAN change

The first network run of the final OMCI policy image passed 18 checks, including PPPoE/NAT, server-loss reconnection, transparent VLAN forwarding, tag translation and return to router mode. The subsequent change from local VLAN 20 to local VLAN 30 did not establish a new PPP session within the unchanged 60-second window. The guest log repeatedly records the laboratory AC rejecting discovery with “No client slots available”. The original report and relevant logs are retained here.

The AC was configured for one session and had no LCP echo monitoring. A session whose termination is not completed can therefore retain the only slot indefinitely. The failure identifies the occupied-slot condition; there is no packet capture proving exactly where termination was lost. The harness now configures the host AC to send LCP echoes every two seconds and retire a peer after three unanswered requests, and captures its PPP log. The one-session limit and the client deadline remain unchanged. No firmware code was changed for this failure.

The final run uses a new private network namespace and overlay with the same rootfs hash. Its result and AC settings are recorded in the current qemu-network report. These results depend on the documented laboratory AC policy and do not guarantee any ISP's session-expiry behavior.
