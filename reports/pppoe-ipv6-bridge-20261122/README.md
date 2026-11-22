# Routed IPv6 and a separate bridged service on PPPoE

The signed 3d50139 SquashFS routed IPv4 and IPv6 over PPPoE on VLAN 20 while passing VLAN 400 directly between its Ethernet interfaces. The provider delegated `2001:db8:4200::/56` through DHCPv6. The LAN client acquired an address from that prefix by SLAAC and learned its default route from a router advertisement. A UDP exchange on the provider interface retained the client's IPv6 source address, and a 1492-byte IPv6 packet crossed PPPoE. The IPv4 controls observed masquerading and transferred 128 KiB of TCP payload in each direction. [Qualification and capture hashes](qualification.json)

A TCP listener on the delegated LAN address also tested inbound firewall behavior. The provider received a reset for the first connection. A WAN-to-LAN rule allowing just that source, destination and TCP port then let the provider reach the listener. The listener saw the provider's IPv6 address and returned the application payload. After removing the rule, a third connection received a reset. The provider capture contains three initial SYNs, one SYN/ACK and two resets. [Firewall checks](qualification.json)

The access concentrator then disconnected. Its PPP interface and IPv6 default route disappeared from the guest. VLAN 400 continued forwarding while the provider was offline. After redial the provider assigned a different IPv4 address and delegated `2001:db8:4300::/56`. The client acquired a new address and again exchanged traffic end to end. Captures from both PPP sessions contain the DHCPv6 Reply with the delegated prefix and UDP traffic in both directions using the client's corresponding address. [Session checks](qualification.json)

Before the outage, during it and after redial, each Ethernet endpoint sent 32 frames that the other endpoint received byte for byte. Half used a single VLAN 400 tag. The other half used outer VLAN 400 and inner VLAN 17. The frames exercised all combinations of priority and drop eligibility. In each direction six control frames used the native LAN or a different VLAN, including the routed VLAN 20. None appeared at the other endpoint. [Frame results](qualification.json)

## Reproducing the test

Run the network lab as root on a Linux host with QEMU for MIPS, PPPoE server support, Kea DHCPv6 and radvd. Set `MALTA_KERNEL` to the control kernel, `HG1_SQUASHFS` to the candidate root filesystem and `OUTPUT` to a new directory. The runner creates private network, mount and process namespaces for the provider and client. It boots a 32 MiB Malta guest with virtual Ethernet and a 1664 KiB JFFS2 overlay. The HG1 optical receiver, OLT provisioning and ASIC forwarding require physical qualification.

```sh
sudo python3 overlay/tools/tenda-hg1/qemu_network_lab.py \
    --pppoe-ipv6-bridge --kernel "$MALTA_KERNEL" \
    --rootfs "$HG1_SQUASHFS" --output "$OUTPUT"
```

The initial test stopped after the traffic checks because its IPv6 preference check still wrote the former GPON setting. The current PPPoE protocol takes this setting from `network.wan.ipv6`. The corrected run exercised the native interface setting, verified restoration of the saved LAN RA, DHCPv6 and NDP settings, and passed all 34 checks. [Network lab](../../overlay/tools/tenda-hg1/qemu_network_lab.py)
