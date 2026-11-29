# GPON activation on the HG1

On 29 November 2026, an HG1 running the r16 optical driver repeatedly lost synchronisation during serial-number discovery on a live GPON line. Over 439.463 seconds, the driver entered O3 from O2 77 times. On each entry it toggled the SerDes clock multiplier and resynchronised the FIFO pointers. The median interval from O3 entry to that operation was 0.231 ms. The receiver returned to O1 a median of 0.592 ms later.

With the fibre connected and the same driver running, changing only `serdes_txpll_relock` from `Y` to `N` let the OLT assign an ONU-ID and complete ranging. The HG1 reached O5 twelve times in 76.275 seconds. Each visit lasted between 1.104 and 1.214 seconds before a direct transition to O2. The optical loss-of-signal indicator stayed clear in the samples.

A separate 18-second capture on the local management monitor recorded 30 baseline Get requests and 30 corresponding Get responses. The transaction IDs and managed entity classes matched, and the responses carried a success result. The trace also contained directed downstream Deactivate_ONU-ID messages.

## OMCI profiles

In separate fibre runs, the generic and Huawei profiles each generated 30 successful Get responses with matching transaction IDs and managed entity classes. With the generic profile, six responses returned an empty attribute mask. The missing attributes were requested through vendor classes 350 and 373. With the Huawei profile, all 30 responses contained the requested mask. Both runs still received directed Deactivate_ONU-ID messages. Each captured two-octet reason was zero, which leaves the OLT's reason unspecified.

The Huawei profile was applied temporarily. When the generic profile was restored, optical initialisation returned `-EIO` and the driver inhibited further restarts. The subsequent reboot restored activation readiness with `init_error=0` and the receiver in O2. The saved configuration files matched their pre-test contents.

## Management traffic on the ASIC

The local management monitor records a generated reply before the NIC transmit call. Two later captures included independent reads of the RTL9602C switch upstream OMCI counters, the management flow's GEM port mapping and its byte count. Across six reply bursts the switch counters advanced by ten packets and 480 bytes per burst. In each burst the management flow was mapped to the OLT-assigned OMCC GEM port and its byte counter showed 530 bytes before deactivation. Subsequent reads of that flow returned zero. The per-burst readings establish that the ASIC accounted for management traffic on the assigned upstream flow. Optical transmission and reception of particular transactions at the OLT remain unverified because the captures came from the HG1. The test had neither an optical tap nor an OLT receive trace.

## Downstream encryption key exchange

On each of the six registrations, a directed Request_Key matched the ONU address used for the password exchange. The firmware marked the key request pending, recorded a staging fault and kept its key-fragment count at zero. In 23 samples during staging, the inactive-role selector read zero and the word-write completion bit read one. These samples capture register state between attempts. A subsequent RAM diagnostic located the failure at the first word's data-port readback. The observer retained zero key payloads.

The OLT deactivated the ONU after these r16 exchanges. The corrected r18 driver subsequently held O5 on the same HG1. [Encryption key staging and the r18 field test](key-staging.md)

## Package change

The HG1-specific `kmod-hg1-gpon` package now loads `luna_gpon` with `serdes_txpll_relock=0`. Both boot autoload and the service start path take their parameters from `/etc/modules.d/06-hg1-gpon`. This option takes effect when the kernel loads the module. An upgrade with the module already running keeps the live parameter until the next load.

The signed candidate is `kmod-hg1-gpon-6.18.63-r17.apk` with SHA-256 `8f7055be7c463266f7b25df61fcb0539f9cc2439d1cc4adbe15e24952d383cee`. Comparison of the verified r16 and r17 package payloads found two changed files, the module autoload entry and the service start script. Both packages contain the same kernel module, SHA-256 `d8125dc4c23d9e84a977d276211b588a2096e4c8fa1b70c0a171225c89744014`. The live fibre test exercised the option on r16. Installation and cold boot of the r17 package remain to be qualified.
