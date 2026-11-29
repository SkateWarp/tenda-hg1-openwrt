# Optical service restart on r19

The physical HG1 loaded the r19 GPON module from RAM above its installed r16 firmware. The module's SHA-256 was `b5af85073bd5920db2d78d1a6039eaa39579e7709f9f1fe3aeeda48ca865c1bc`. It registered in O5 with the same saved identity, baseline OMCC version `0x86` and genuine OMCI result codes. An on-device subscriber-line observer recorded five OLT traffic descriptor Creates with CIR and PIR both set to 167,772,125 bytes/s. [Signed source and package revision](https://github.com/SkateWarp/tenda-hg1-openwrt/commit/de42f6cb35b354fc9e8eea49209aaf31402857b2)

The VLAN 100 WAN completed IPv4 PPPoE negotiation. Two Internet pings explicitly sourced from the PPP interface returned in about 40 ms. The active transmit path selected GEM 261, SID 1 and queue 32, with raw CIR and PIR both 167772. The router installed IPv4 forwarding and NAT. Its LAN forward counters were zero at the pre-stop sample, so this trial directly demonstrates Internet connectivity from the HG1. The earlier r18 trial provides independent evidence of LAN client forwarding.

## First failure during restart

The test closed PPP and stopped the optical worker through its existing service interface, synchronized the stored emergency-stop state and requested startup through the production provisioning helper. Before the stop, the identity was staged, activation was ready and no failure was recorded. Immediately after the stop, activation was disabled and the diagnostic still recorded no failure. Reapplying the same identity then failed in the upstream data queue drain. The driver had not published the identity for the new session.

| Sample | Activation ready | Identity staged | First phase | Errno | Dirty mask |
|---|---:|---:|---|---:|---:|
| Before stop | 1 | 1 | none | 0 | 0 |
| After stop | 0 | 1 | none | 0 | 0 |
| After the restart request | 0 | 0 | queue-drain-data | -145 | 23 |

The MIPS target defines `ETIMEDOUT` as 145. The dirty mask retained allocation, queue pair, downstream GEM and upstream stamp ownership. The driver kept all three optical inhibit flags asserted. The cached ONU state still read 5 after the optical worker stopped. Activation readiness and the inhibit flags establish that the connection was down at that point.

The diagnostic locates the failure within the data queue drain. It does not distinguish an engine already busy before the command from a command that failed to complete after the driver issued it.

With the optical worker still stopped, a separate read-only probe sampled the queue-drain command register twice. Both reads returned `busy=1 qid=32`. Queue 32 was the same queue that had carried VLAN 100 immediately before the stop. Each sample performed one 32-bit read, and the probe exposed no write operation. The samples establish that the engine still reported busy after the failure. They do not timestamp when the command became busy.

## Return to service

A clean Linux reboot followed by a second RAM load of the same r19 module restored registration with the same OMCC version. The OLT again created all five high-rate descriptors. VLAN 100 selected GEM 261 and queue 32 with the same CIR and PIR fields. The HG1 negotiated PPPoE, installed the IPv4 NAT rules and received an Internet echo reply. Its optical status showed activation ready, O5, clear LOS and zero recorded O5 losses. The same read-only command probe then returned `busy=0 qid=33` twice. With the engine idle, 33 is the retained command selector. The service ownership check separately identified queue 32 for VLAN 100. No firmware, bootloader or factory data was flashed during the trial.

After recovery the Ethernet client renewed its DHCP lease at 192.168.1.100. The router counted 313 forwarded packets from this host through PPP and 251 established or related packets returning through Ethernet. Both WAN forward-drop rules still had zero matches. The owner then bound an IPv4 HTTPS request to that Ethernet address on Windows and received HTTP 200. This confirms end-to-end Internet access through the restored r19 LAN gateway.
