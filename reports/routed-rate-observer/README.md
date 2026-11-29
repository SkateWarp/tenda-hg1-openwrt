# Measuring the router during a speed test

The endpoints measure delivered throughput. This optional observer records CPU ticks and Ethernet bytes on the HG1 during the same interval. It samples conntrack and the Realtek NAT engine only at the start and end. It prints aggregate counts and interface names. Run it from the router's temporary filesystem with the existing BusyBox utilities.

For a one-minute test on the copper port, run `sh /tmp/router-rate-observe.sh eth0 30 2` at the console. The arguments select the interface, the number of intervals and seconds between samples.

To calculate decimal Mbit/s, multiply the byte difference by eight and divide by the elapsed uptime in seconds and one million. On an isolated Ethernet port facing the client, receive bytes count traffic arriving from the client and transmit bytes count traffic sent back. Other traffic on that port contributes to the counters. Discard an interval if its interface index changes or a counter moves backwards. Hardware-forwarded frames can bypass Linux counters. Report application throughput from the receiver.

For CPU busy percentage, subtract the change in idle and I/O-wait ticks from the change in total ticks, then divide by the change in total and multiply by 100. Softirq percentage uses the change in softirq ticks over that same total. Total ticks include fields through steal. Linux includes guest time in user and nice time.

The boundary records count connections across the device. Hardware-flagged entries count under `hw`. Entries with only the software offload flag count under `sw_only`. The Realtek `hits_now` and `hits_seen` fields reflect outbound NAPT slot activity. They provide neither byte counts nor a downstream packet count. Confirming that a particular flow took the hardware path requires matching the translated connection and testing the forwarding control. [Physical ASIC tests](https://github.com/SkateWarp/tenda-hg1-openwrt/blob/9ee01f122e9bc51ed6236e1ff8880995e6016816/reports/pppoe-throughput-20261118/README.md)

On November 29 the observer ran from tmpfs on a physical HG1 with the fiber disconnected. It sampled three one-second intervals. At both boundaries it recorded a disabled hardware engine, GPON inhibition, and zero software- or hardware-offloaded connections. The Ethernet and CPU counters remained readable throughout. The small increase in Ethernet bytes was background traffic. [Physical output](no-fiber-sample.txt) · [Observer](router-rate-observe.sh)
