# Windows IPv4 half-bridge trial

The HG1 offered the IPv4 address of its existing VLAN 100 PPPoE session to the isolated Windows PC. Windows accepted the address and both gateway routes. Its first source-bound HTTPS request timed out. Router mode had passed the same test on this PC immediately before the handoff.

## What reached the PC

The physical HG1 ran the r19 GPON module in RAM on the installed r16 system. It stayed in O5 with LOS clear and zero recorded O5 losses. The baseline OMCC version was 0x86. The field adapter used the installed half-bridge helper for address handoff, DHCP options, routes and neighbor handling. It ran dnsmasq directly in the recovery shell and replaced the firewall table dedicated to the test PC. The DHCP configuration for this trial supplied 1.1.1.1 as the resolver.

The first attempt exposed a timing dependency in the recovery shell. BusyBox rejected a fractional sleep while the watchdog was starting, and the adapter restored router mode. A RAM copy of the adapter used a whole-second wait. With that change, the helper activated, retained the existing PPP session and issued its address to the authorized client. Ethernet 2 reported a 1000 Mb/s link in both directions.

Windows reported a preferred IPv4 address with a prefix length of 32. Its routing table contained an on-link host route to 192.168.1.1 and a default route through 192.168.1.1 on the same interface. Both routes had metric 1. Windows kept the gateway neighbor in the Incomplete state. A ping bound to the leased address returned a local transmit failure. HTTPS to a hostname timed out, and a subsequent HTTPS request to a numeric address failed at the local bind. Neither request produced an HTTP response.

During the first sampling interval, the HG1 recorded 20 downstream packets totaling 1,033 bytes against the client's forwarding rule and zero packets against its upstream rule. Those counters establish which rules matched. The downstream count does not establish that Windows accepted those packets or that they belonged to the failed HTTPS requests.

## Recovery and reproduction

At the end of the trial, the HG1 withdrew the public handoff, restarted private LAN DHCP and restored the original IPv4 masquerade rule. The source-bound HTTP 200 from before the handoff remains the successful physical router-mode result. The owner then returned the fiber to the usual ONT. The trial used RAM and left the installed firmware intact.

A fresh Linux network namespace reproduced the gateway neighbor failure with synthetic addresses. The handoff removed the PPP address from the local routing table while the address remained assigned to the PPP interface. Starting with an empty client neighbor cache, the router did not answer a gateway ARP request sourced from that address. A strict reverse-path lookup on the handoff LAN changed the result and permitted the exchange. This identifies a Linux forwarding behavior capable of producing the Windows observation. The physical trial did not capture an ARP frame or Windows address-conflict probes.

The earlier MIPS guest had previously used the same gateway in router mode. Its DHCP tests verified the public lease, route encoding, peer DNS replacement and traffic after redial. A release test for this failure must also start with an empty client neighbor cache and exercise address-conflict detection before the client installs the lease.
