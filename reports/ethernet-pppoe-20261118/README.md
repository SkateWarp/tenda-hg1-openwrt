# PPPoE and IPv4 NAT on the HG1 Ethernet port

On 18 November 2026 a physical Tenda HG1 transferred 32,000, 70,000 and 1,000,000 bytes in each direction with OpenWrt terminating PPPoE. Every transfer completed with the expected SHA-256 digest using CPU forwarding, using the Realtek ASIC, and after returning to CPU forwarding. The accelerated Ethernet path carried a full megabyte in each direction without the stall seen in earlier vendor-firmware downloads. GPON reception, GEM classification and the downstream ACL relative to NAT still require a separate optical test.

## Topology

One PC supplied two Ethernet endpoints in separate Linux network namespaces. Its LAN client used 192.0.2.2 on VLAN 3901. Its access concentrator used VLAN 3902 and hosted a TCP server at 203.0.113.7. Both endpoints reached the HG1 over one physical Ethernet cable, with the frames captured on the PC adapter. Neither namespace had a direct route to the other. The HG1 negotiated PPPoE session 1, a local IPv4 address of 198.51.100.2 and an MTU of 1492. The concentrator observed the translated address and original client port on every established connection.

The original U-Boot verified and loaded a diagnostic kernel into RAM. Linux 6.18.63 ran with the NOR driver compiled for read-only access, a read-only SquashFS root and a RAM overlay. The optical driver stayed unloaded. The diagnostic used the same NAPT and reverse translation table operations as the community driver. A device tree flag enabled a small test interface that selected the two copper VLANs and installed six known TCP tuples. The production optical admission logic and automatic flow installation were outside this test.

## Received application bytes

Upload starts at the LAN client. Download starts at the PPPoE-side server on a connection initiated from the LAN. The requested sizes are decimal byte counts. Each cell contains the byte count reported by the receiving application and verified against its expected payload.

| Direction | Requested bytes | CPU before | ASIC with CPU forwarding blocked | CPU after |
| --- | ---: | ---: | ---: | ---: |
| Upload | 32,000 | 32,000 | 32,000 | 32,000 |
| Download | 32,000 | 32,000 | 32,000 | 32,000 |
| Upload | 70,000 | 70,000 | 70,000 | 70,000 |
| Download | 70,000 | 70,000 | 70,000 | 70,000 |
| Upload | 1,000,000 | 1,000,000 | 1,000,000 | 1,000,000 |
| Download | 1,000,000 | 1,000,000 | 1,000,000 | 1,000,000 |

## Evidence of hardware forwarding

The handshakes ran through Linux. Before releasing each accelerated payload, the controller read the two linked translation entries back from the ASIC and installed drop rules for both directions of that TCP connection in the Linux forward hook. Each of the six outbound entry activity indicators changed from zero to one. The counter records an observation of activity for the connection. Some packets were also presented to Linux and its rules dropped them. Both VLANs of the physical adapter capture contained the complete application payload, with the expected translated IP addresses, for all six accelerated transfers.

A separate pair of controls isolated the downstream direction from an upstream request to start sending. The client and server took their start signal independently from the PC after the TCP handshake. With the ASIC enabled and the test tuple absent, the receivers got zero of 70,000 bytes in both directions. Linux counted 14 upstream packets dropped in the upload test and 11 downstream packets dropped in the download test. With fresh hardware entries installed, the receivers got all 70,000 bytes in both directions under the same drop rules. The activity bit changed again on each entry. This independently started download also verifies downstream forwarding while Linux was dropping the matching traffic. The hardware diagnostic exposes an outbound activity bit for the bidirectional connection.

Each endpoint capture reproduced every byte of all 20 successful transfers. The capture from the physical adapter also reproduced each main CPU and ASIC payload. On the final supplemental CPU download, the adapter capture ended 2,080 bytes short on VLAN 3901. Both endpoint captures and the receiving application independently verified that last megabyte. In the accelerated runs, data frames arrived with IPv4 TTL 63 after entering with TTL 64. In the CPU runs the receiver-side captures contained both TTL 63 and TTL 64. The capture does not establish the cause of that difference. Throughput, long-running session stability and upstream ISP behaviour were outside the measurement.

## Device state and records

The lab stopped PPPoE, removed both temporary VLAN devices and the nftables rules, and disabled IPv4 forwarding and ASIC lookup. The driver showed zero remaining neighbour, outbound and inbound reservations. SHA-256 measurements for all seven NOR partitions matched the pre-boot readings over the full 8,388,608 bytes, including the bootloader, both environment areas, factory configuration and user overlay. The board was left running the read-only RAM diagnostic with Ethernet management and the serial console available. A power cycle starts the installed firmware through the original bootloader.

The results file lists the payload digests, observed byte counts, translation table indices, per-connection activity, Linux drop counters and capture digests. The patch records the changes to the previous read-only diagnostic kernel used on this board. The raw packet captures and per-partition digests are retained with the local test evidence. [Measurements](results.json) · [Diagnostic kernel changes](ethernet-fixture.patch)

