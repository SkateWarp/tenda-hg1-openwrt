# Physical IPv4 loopback on r21

The physical HG1 received **315.968 Mbit/s** on one TCP stream to 127.0.0.1 while running the installed r21 full firmware. Both iperf3 3.22 processes ran on the ONT from a temporary directory. The server bound only to loopback and accepted one client. The receiver measured 10.005638 seconds. [Recorded counters](result.json)

| Application endpoint | Reported rate | Reported bytes |
| --- | ---: | ---: |
| Client sender | 316.191 Mbit/s | 395,444,224 |
| Server receiver | 315.968 Mbit/s | 395,182,080 |

The sender reported zero TCP retransmissions. Its application count exceeded the receiver's count by 262,144 bytes at the end of this timed run. The record contains no packet capture, TCP queue snapshots or application drain measurement to establish the cause. A packet loss rate cannot be derived from those two byte counts. The test exercised the local TCP stack and CPU. It did not traverse Ethernet, PPPoE forwarding, GPON or a hardware NAT mapping.

The earlier RAM-boot measurement used the same signed binaries and recorded 328.611 Mbit/s at the receiver, 328.679 Mbit/s at the sender and one retransmission. These are two individual observations with different firmware states. [Previous physical run](../physical-loopback-20261115/README.md)

## Repeating the measurement

The gzip archive was 79,607 bytes, SHA-256 \`b1f718cd31649e2ed48d2ce5f626ce11fb6cd7f5626e5a25f8b3d0dba6ff1622\`. It contains the original signed-package payloads for iperf3, libiperf and libatomic, plus a hash list and the loopback wrapper. The firmware supplies musl and libgcc. With loopback configured and the verified archive in RAM, run the following from the ONT shell.

\`\`\`sh
archive=/tmp/iperf3-loopback.tar.gz
printf '%s  %s\n' b1f718cd31649e2ed48d2ce5f626ce11fb6cd7f5626e5a25f8b3d0dba6ff1622 "$archive" | sha256sum -c - || exit 1
workdir="$(mktemp -d /tmp/iperf3-check.XXXXXX)" || exit 1
(cd "$workdir" && tar -xzf "$archive") && sh "$workdir/run-loopback"
\`\`\`

The wrapper checks its executable and libraries, starts a one-shot server on 127.0.0.1:39227, and runs a ten-second client with one stream. It prints rates in bits per second, the two byte counts, retransmissions and duration. The archive and extracted files stay in RAM. [Package and payload hashes](../physical-loopback-20261115/result.json)
