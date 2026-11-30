# Measuring the router during a speed test

The endpoints measure delivered throughput. This optional observer records CPU ticks and Ethernet bytes on the HG1 during the same interval. It samples conntrack and the Realtek NAT engine only at the start and end. It prints aggregate counts and interface names. Run it from the router's temporary filesystem with the existing BusyBox utilities.

For a one-minute test on the copper port, run `sh /tmp/router-rate-observe.sh eth0 30 2` at the console. The arguments select the interface, the number of intervals and seconds between samples.

## Arming before a field test

Copy `router-rate-observe.sh` and `router-rate-trigger.awk` into the same directory in the ONT's `/tmp`. Keep the console connected or redirect its output to a file in tmpfs. To watch the negotiated PPP interface for up to ten minutes, run

```sh
sh /tmp/router-rate-observe.sh --arm pppoe-wan --wait 600 --post 60
```

The observer prints `armed` after its first valid sample. For a full baseline, allow six seconds of quiet traffic before starting the endpoint test. The default interval is two seconds. Two consecutive intervals at or above 1,000 decimal kbit/s on the same interface counter confirm a trigger. On the ONT's PPP interface, `rx` normally carries downloaded traffic and `tx` carries uploaded traffic. Both directions can qualify together. Run one receiver test at a time and record its start, finish and delivered byte count. Other traffic on the PPP interface can also trigger the observer.

The threshold sits above the traffic in the available post-test field samples, whose largest interval averages were 0.366 Mbit/s received and 0.018 Mbit/s transmitted. It is well below the lowest reported bulk rate of 10 Mbit/s at this site. For a slower service or a busy interface, set `--threshold-kbps` explicitly. Set `--interval` in whole seconds. The interval must fit twice inside the wait window.

At confirmation, the observer prints the direction and the uptime at both the start and the end of the two qualifying intervals. It emits up to three preceding baseline intervals, those two trigger intervals and subsequent samples until `--post` seconds have elapsed after confirmation. A four-second transfer can therefore qualify even when only one direction is busy. An early transfer can have a shorter baseline. Rates and CPU percentages should be calculated from the recorded uptime and counter differences. A final interval can extend beyond the requested window by one sampling period. The observer buffers six samples in memory before the trigger. It opens no output file itself.

| Final outcome | Exit code | Interpretation |
| --- | ---: | --- |
| `complete` | 0 | Sustained traffic was observed and the post-trigger window completed. |
| `timeout` | 3 | The wait expired before either direction met the sustained threshold. The last baseline samples are retained. |
| `unavailable` | 4 | The interface or another required sample input could not be read or represented accurately. |
| `discontinuity` | 5 | The interface index changed, a counter decreased, uptime failed to advance, the CPU deltas were inconsistent, or an interval exceeded three times the requested period. The output ends at the last valid sample. |

An argument error exits with code 2. Events labeled `arm` and `finish` bracket the observer's lifetime. Their conntrack and ASIC counts cover the entire device and can include activity during the wait. The finish read can follow the last timestamp by one sampling period. Use the endpoint and any separately matched per-flow evidence for attribution. A PPP reconnection that reuses the interface index and leaves every observed counter increasing cannot be identified from these counters alone. [Physical field comparison](https://github.com/SkateWarp/tenda-hg1-openwrt/blob/5b0b57bff5da76e3127d36f8d4c68c5192423c0f/reports/r21-halfbridge-throughput/README.md)

## Interpreting the counters

To calculate decimal Mbit/s, multiply the byte difference by eight and divide by the elapsed uptime in seconds and one million. On an isolated Ethernet port facing the client, receive bytes count traffic arriving from the client and transmit bytes count traffic sent back. Other traffic on that port contributes to the counters. Discard an interval if its interface index changes or a counter moves backwards. Hardware-forwarded frames can bypass Linux counters. Report application throughput from the receiver.

For CPU busy percentage, subtract the change in idle and I/O-wait ticks from the change in total ticks, then divide by the change in total and multiply by 100. Softirq percentage uses the change in softirq ticks over that same total. Total ticks include fields through steal. Linux includes guest time in user and nice time.

The boundary records count connections across the device. Hardware-flagged entries count under `hw`. Entries with only the software offload flag count under `sw_only`. The Realtek `hits_now` and `hits_seen` fields reflect outbound NAPT slot activity. They provide neither byte counts nor a downstream packet count. Confirming that a particular flow took the hardware path requires matching the translated connection and testing the forwarding control. [Physical ASIC tests](https://github.com/SkateWarp/tenda-hg1-openwrt/blob/9ee01f122e9bc51ed6236e1ff8880995e6016816/reports/pppoe-throughput-20261118/README.md)

On November 29 the observer ran from tmpfs on a physical HG1 with the fiber disconnected. It sampled three one-second intervals. At both boundaries it recorded a disabled hardware engine, GPON inhibition, and zero software- or hardware-offloaded connections. The Ethernet and CPU counters remained readable throughout. The small increase in Ethernet bytes was background traffic. [Physical output](no-fiber-sample.txt) · [Observer](router-rate-observe.sh)

## Armed-mode qualification

The 21 replay cases ran on host GNU awk and BusyBox awk, then on the BusyBox shipped in the r21 HG1 userspace under a MIPS Malta kernel. They check exact output and exit codes for download-only and upload-only workloads, both directions, threshold edges, intermittent bursts, missing input, a replaced interface, counter regressions and a gap in sample time. The guest also ran the complete shell command against its loopback interface. A timed ICMP workload triggered both directions and completed the requested post-trigger capture. Separate command runs reached the idle deadline, detected a missing interface and reproduced the original positional output. These are observer tests. No physical throughput measurement was made. [Qualification receipt](armed-qualification.json)

To replay the deterministic cases on a development host, run `AWK="busybox awk" python3 test_rate_trigger.py` from this directory.
