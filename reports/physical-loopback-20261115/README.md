# TCP loopback on the HG1

The physical HG1 ran the panel qualification image in RAM. A server and client from OpenWrt's iperf3 3.22 package both used IPv4 loopback. One default TCP stream sent 328.679 Mbit/s and received 328.611 Mbit/s over 10.007 seconds. The sender recorded one retransmission. Client and server CPU use were 47.64% and 48.29%, respectively, on the same processor. The measurement covers the local TCP stack and CPU. [Firmware and RAM boot](../panel-migration-20261115/README.md) · [Measurement](result.json)

The iperf3 package and its two libraries were built from the candidate's pinned OpenWrt package feed and toolchain. Their signatures verified against the build's trusted key. The files ran from a temporary directory in RAM with their hashes checked on the device. The daemon listened on 127.0.0.1 and was stopped at the end of the test. The temporary files were removed.
