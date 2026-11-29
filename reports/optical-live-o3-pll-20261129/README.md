# GPON activation on the HG1

On 29 November 2026, an HG1 running the r16 optical driver repeatedly lost synchronisation during serial-number discovery on a live GPON line. Over 439.463 seconds, the driver entered O3 from O2 77 times. On each entry it toggled the SerDes clock multiplier and resynchronised the FIFO pointers. The median interval from O3 entry to that operation was 0.231 ms. The receiver returned to O1 a median of 0.592 ms later.

With the fibre connected and the same driver running, changing only `serdes_txpll_relock` from `Y` to `N` let the OLT assign an ONU-ID and complete ranging. The HG1 reached O5 twelve times in 76.275 seconds. Each visit lasted between 1.104 and 1.214 seconds before a direct transition to O2. The optical loss-of-signal indicator stayed clear in the samples.

A separate 18-second capture on the local management monitor recorded 30 baseline Get requests and 30 corresponding Get responses. The transaction IDs and managed entity classes matched, and the responses carried a success result. The trace also contained directed downstream Deactivate_ONU-ID messages. The driver exposes the upstream response to the monitor before calling the NIC transmit function. These observations confirm local generation of the replies. Hardware transmission on the management GEM port, OLT reception, the reason for deactivation, and subscriber VLAN forwarding still require independent evidence.

## Package change

The HG1-specific `kmod-hg1-gpon` package now loads `luna_gpon` with `serdes_txpll_relock=0`. Both boot autoload and the service start path take their parameters from `/etc/modules.d/06-hg1-gpon`. This option takes effect when the kernel loads the module. An upgrade with the module already running keeps the live parameter until the next load.

The signed candidate is `kmod-hg1-gpon-6.18.63-r17.apk` with SHA-256 `8f7055be7c463266f7b25df61fcb0539f9cc2439d1cc4adbe15e24952d383cee`. Comparison of the verified r16 and r17 package payloads found two changed files, the module autoload entry and the service start script. Both packages contain the same kernel module, SHA-256 `d8125dc4c23d9e84a977d276211b588a2096e4c8fa1b70c0a171225c89744014`. The live fibre test exercised the option on r16. Installation and cold boot of the r17 package remain to be qualified.
