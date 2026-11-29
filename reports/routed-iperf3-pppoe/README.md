# Routed TCP goodput over PPPoE

This benchmark measures application bytes received across a router terminating PPPoE and translating IPv4. The repeatable control uses a Linux LAN client, a forwarding router, a PPPoE access concentrator, and a WAN server in four separate network namespaces. The router runs Linux software NAT. All four endpoints share the test host's CPU and memory subsystem. Test traffic stayed within these namespaces.

## Results

| Concurrent TCP streams per direction | Upload alone | Download alone | Simultaneous upload | Simultaneous download |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 2,865.5 | 2,337.1 | 2,991.0 | 2,336.7 |
| 4 | 10,406.2 | 8,757.4 | 9,203.5 | 7,586.6 |

| One-minute simultaneous run | Upload Mbit/s | Download Mbit/s | Lowest full upload interval Mbit/s | Lowest full download interval Mbit/s |
| --- | ---: | ---: | ---: | ---: |
| 4 streams per direction | 8,777.0 | 7,422.0 | 4,791.9 | 3,585.4 |
| 8 streams per direction | 11,009.3 | 10,387.4 | 10,025.6 | 5,377.2 |

The upload sender was the LAN client. The download sender was the WAN server. Each bidirectional case ran both senders together using iperf3 `--bidir`. Each of the three short rounds measured 15 seconds after three seconds of warm-up. The table gives the median receiver rate across those three rounds in decimal Mbit/s. A four-stream bidirectional run opens four TCP data connections in each direction. The separate one-minute runs show what the same host delivered over a longer window.

Across the 18 short tests, the TCP senders counted 4,531 retransmissions on upload and 5,984 on download. Across the two one-minute tests they counted 12,407 and 11,688, respectively. During the short tests, the router recorded 256 TX drops on `access.100`. During the one-minute tests, the router recorded 614 TX drops on `access.100`. The LAN, VLAN and PPP device counters recorded zero RX or TX errors.

Every reported byte total agrees with the count at the receiving endpoint. The [per-run measurements](measurements.json) contain unrounded receiver rates, bytes and elapsed times, sender retransmissions, concurrent stream counts, path counters, and SHA-256 digests of the original endpoint output. The [receiver intervals](receiver-intervals.csv) come from the receiving endpoint in each direction. iperf3 can emit a short final sample at shutdown. The minimum interval rate in the measurements uses samples lasting at least 0.8 seconds. TCP retransmissions count sender retries. Measuring the fraction of original packets lost on a physical link would require an independent packet observation.

## Test path

The client at `192.0.2.2` sent traffic through its LAN gateway to `203.0.113.2` behind the access concentrator. The router and concentrator negotiated a kernel PPPoE session over 802.1Q VLAN 100 with MTU 1492. A 1492-byte IPv4 packet with fragmentation prohibited reached the server before the TCP test. The server saw the router's PPP address, `198.51.100.2`, on every test data connection. Forwarding counters advanced in both directions. The nftables postrouting rule counted 78 new NAT bindings in the matrix and 26 in the one-minute tests. These totals match one control connection per run plus every requested data connection.

The iperf3 TCP target bitrate was zero, socket pacing was disabled, and the namespace router had no queueing rate limiter. Real TCP congestion control, host scheduling, and CPU capacity still affect the results. Virtual Ethernet and Linux segmentation offloads also affect packet counters and achievable throughput. The rates characterize the benchmark host using this exact path.

## Running the benchmark

Both benchmark tools run on the test hosts. For the isolated test, use Linux with network, mount, and PID namespaces, kernel PPPoE, Python 3, iproute2, nftables, the `rp-pppoe` client and concentrator, pppd with the `rp-pppoe.so` plugin, iputils and util-linux. The fixture was exercised with iperf3 3.22 on both endpoints. Use a new output directory for each run.

```sh
sudo python3 tools/netns_pppoe_benchmark.py --output results/matrix
sudo python3 tools/netns_pppoe_benchmark.py --output results/minute \
    --modes bidir --streams 4 8 --repeat 1 --duration 60 --omit 3
```

To use a separate router and two test hosts, start the iperf3 server on the independently reachable WAN endpoint. Run the client tool on the LAN host, supplying its LAN address and the actual WAN server address. These example addresses belong to the isolated fixture. Use the same iperf3 version on both ends and enable JSON output on the server so the client can retrieve both endpoint reports.

```sh
iperf3 -s -4 -B 203.0.113.2 -J
python3 tools/benchmark_routed_tcp.py --bind 192.0.2.2 --server 203.0.113.2 \
    --output results/gateway --streams 1 4 --duration 15 --omit 3 --repeat 3
```

A router's physical limit requires two endpoints with enough capacity to drive its independent Ethernet and optical ports under controlled conditions. A remote server reached through a subscriber plan measures the shaped path as well as the router. The earlier HG1 bench shared one full-duplex Gigabit Ethernet port between LAN and WAN VLANs. Each forwarded payload crosses that port once on ingress and once on egress. When upload and download run together, they share each physical link direction. On that single-port setup, the measured single-stream one-way medians were 135.8/152.2 Mbit/s using CPU NAT and 387.7/426.1 Mbit/s using ASIC NAT, in upload/download order. The RAM diagnostic installed and verified the measured TCP flows in hardware. The earlier test measured the two directions separately, with a Windows packet relay in the path. [Physical HG1 bench and ASIC flow evidence](../pppoe-throughput-20261118/README.md)
