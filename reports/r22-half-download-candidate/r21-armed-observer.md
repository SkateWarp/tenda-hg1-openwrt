# Capturing the next half-bridge speed test

On the installed r21 HG1, the observer reported an unavailable interface when PPP was down. On loopback it waited through five seconds of quiet, triggered when delayed ICMP traffic crossed the threshold, retained the preceding samples and recorded the requested post-trigger interval. Both script digests were checked on the board before execution. The test used RAM, a one-second sampling interval and a 1 kbit/s threshold for the small local packets. It measured the observer's timing and return codes. The PPP field run will use the standard threshold.

For a field test, put both scripts in the same temporary directory. When the half bridge is up, start the following command at its serial console. Wait for the armed message and six seconds of quiet before starting the wired client's test in one direction. Save the receiving client's result and the matching time window. Repeat the procedure for the other direction. The observer reports aggregate switch and conntrack counters at the boundaries. Attribution of a particular flow to the ASIC needs matching hardware evidence.

~~~sh
sh router-rate-observe.sh --arm pppoe-wan --wait 600 --post 60
~~~

The previous 45/64 Mbit/s reading came from the wired endpoint. Its high-volume transfer fell outside the retained CPU sampling interval. The armed capture allows the endpoint and router records to be aligned on the next run. [Physical instrument self-test](r21-armed-observer.json) · [Observer scripts and options](https://github.com/SkateWarp/tenda-hg1-openwrt/tree/37f7cdc2fffa4b68a202077d45cc601265cdde97/reports/routed-rate-observer)
