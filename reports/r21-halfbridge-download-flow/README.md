# Half-bridge software flowtable on PPP download

The sealed r21 full image (port policy 24) kept software offload disabled in half-bridge mode. A lab-only flowtable attached to the negotiated PPP interface accelerated the **download** direction of an established TCP connection. Every measured upload continued through the ordinary forward hook, where the half-bridge checks the selected client's Ethernet source address and the handed-off IPv4 address.

This matters for anyone considering the global firewall switch. The image's firewall4 template puts its generic flow-enrollment statement before the forward-chain prepend that installs the half-bridge rules. A Linux flowtable hit then skips the forward hook. The lookup key includes the input interface, IP and transport tuple, and encapsulation; the client's source MAC is absent. Enabling the general table would therefore change where the package enforces ownership. [Linux 6.18 flowtable documentation](https://docs.kernel.org/6.18/networking/nf_flowtable.html)

## Direction and retirement on one live TCP connection

An isolated 32 MiB MIPS guest used the released SquashFS with a substitute Linux 6.18.63 Malta kernel. A real PPPoE access concentrator terminated VLAN 100. The normal half-bridge helper handed the PPP address and classless routes to the selected client over DHCP. The experiment installed an independent software table only inside the guest and hooked it only on `pppoe-wan`. An enrollment rule at forward priority +10, after firewall4, admitted established TCP for the selected MAC and public /32 on the authorized LAN-to-PPP path to one synthetic test endpoint. No hardware offload was requested.

Each phase used the same TCP socket, PPP session, client and address. The client and WAN endpoint each verified 128 blocks of 768 bytes per measured phase (98,304 bytes in each direction). The forward counters matched the test socket's TCP service port by direction. Counts are kernel packets at those hooks. Sustained throughput requires a timed benchmark.

| Phase | Conntrack offload | Ordinary upload packets | Ordinary download packets | PPP ingress before / after flowtable |
| --- | --- | ---: | ---: | ---: |
| Shipped half-bridge | Off | 130 | 128 | 128 / 128 |
| PPP download table enrolled | On | 130 | 0 | 128 / 0 |
| Private table deleted with the TCP session alive | Off | 130 | 128 | 128 / 128 |
| Fresh private table enrolled | On | 130 | 0 | 128 / 0 |

A second cold boot reproduced all four phases. Its additional source and TCP-port counters at PPP ingress priorities −1 and +1 surrounded the test table at priority 0. Both accounted for all 128 return packets when the table was absent. With the table active, all 128 appeared before it and none after it, while the client still verified every echoed byte.

The client could still reach the management gateway from its ordinary private address. That address could not reach the synthetic WAN while the selected-client TCP connection remained active. The experiment exercised the existing private-source restriction independently of the fast download. The physical optical driver, the ASIC and the user's line were outside the test.

## Ownership lifetime

The production helper keys a handoff by the PPP address, management gateway, owner MAC, both interface indices, MTU and DNS. Its withdrawal path clears the live forwarding rules before retiring DHCP, its host route and the permanent neighbor. Linux handles a device-down event by tearing down flow entries whose stored input ifindex in either direction matches the departing device. In the guest a genuine netifd WAN-down removed the tested offload flag while the separately owned nft table still existed.

On the second boot the endpoints deliberately left the test socket idle after the last measured block. Stopping the normal half-bridge helper removed its ordinary allow rules, but the independent table’s existing conntrack entry still showed `[OFFLOAD]`. Replacing the synthetic PPP address in Linux on that same up interface also left the flag set. The recorded ifindex remained the same. Taking the PPP interface down cleared the flag. These last observations concern cached state. The client sent no application data under the retired handoff, and this manual renumber did not model an IPCP exchange. [Test results](results.json)

For an implementation, the helper would also need to retire its dedicated flowtable and enrollment rule *before* changing forwarding ownership, DHCP or routes, including same-interface address updates. The rule and table should be session-owned, destroyed together, and recreated only once the replacement session's existing checks pass. A failed retirement must prevent the replacement handoff from opening. Mode transitions and firewall reloads must apply the same lifetime rule. Keeping LAN and carrier interfaces out of the download flowtable preserves per-packet upload checks. The experiment made no change to the release configuration.
