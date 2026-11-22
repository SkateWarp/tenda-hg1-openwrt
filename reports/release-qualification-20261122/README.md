# HG1 release qualification on 22 November 2026

The signed v3 single-slot candidate was built from source revision `3d50139` on the pinned OpenWrt snapshot `r0-17e9e83` with Linux 6.18.63. The bundle passed all 29 listed SHA-256 checks. GnuPG verified the checksum manifest and both firmware image signatures.

The physical HG1 accepted the exact 5,058,815-byte sysupgrade image in `sysupgrade -T`. The SHA-256 of the copy in the router's RAM matched the signed local image. The boot ID remained the same through validation. Before installation, the running firmware reported LuCI GPON package 34 and port policy 18, while the candidate supplies versions 35 and 19. [Physical image validation](physical-image-preflight.json)

Both MIPS Malta configurations booted the exact candidate SquashFS with 32 MiB of emulated RAM. LuCI responded over emulated Ethernet. The base ran with the optical driver and provisioning package absent. The guest installed the signed OMCI CLI package, kept it across a reboot and restored its packaged defaults through the normal factory-reset entry point. LuCI responded again after the reset. The Malta control kernels exercise userspace and package behavior. The HG1 optical transceiver, hardware NAT and onboard NOR remain physical test subjects. [First Malta run](malta-qemu-r2.json) · [Second Malta run](malta-qemu-r3.json)

The first QEMU attempt encountered a serial socket that existed before QEMU was ready to accept the connection. The runner now retries the connect operation within its existing startup deadline. Both completed runs used the corrected runner.

With fibre disconnected, the installed optical driver reported O1 with LOS, successful driver and activation initialization, and no pending NIC reset. The optical test on an active operator service still needs to verify O5 registration, OMCI provisioning, routed PPPoE and the services carried by the configured GEMs. Hardware NAT on the GPON route remains gated while downstream service isolation before NAT is unverified. [Routing policy qualification](../routed-acceleration-20261117/) · [Copper PPPoE throughput](../pppoe-throughput-20261118/)

The full optional package set was installed in a separate Malta run on a 1,664 KiB JFFS2 overlay. Package installation scripts were disabled for that run. With only 16 KiB free before the reset request, the normal reset retained all 11 package versions and the GPON and SIP payload digests. It restored the package configuration, disabled optical startup, and left 636 KiB free. The prepared build tree also passed 77 routing, VLAN translation, OMCI service and switch policy tests. [Nearly full overlay reset](malta-near-full-reset.json) · [Host and MIPS test log](host-routing-omci.log)

COM8 captured the original U-Boot loading Linux after cold power-on. The installed firmware mounted the physical JFFS2 overlay, reported Ethernet forwarding at about 60 seconds of kernel uptime, and accepted authenticated SSH by the sample at 68.19 seconds. The boot ID changed. The driver reported O1 with expected LOS, no initialization error and no pending NIC reset. The optical startup logs showed the SerDes and PON block becoming ready, with no optical timeout. This physical cold boot exercised the previous release, `35e3919`. [Cold boot measurements](physical-cold-boot.json)

## Installation on the physical HG1

Before the upgrade, all seven partitions were copied from the device and checked against the live NOR. The standard OpenWrt updater installed the signed image on the existing single-slot layout. The serial console recorded the original U-Boot loading the candidate kernel and Linux mounting the JFFS2 overlay. A separate read of the kernel and SquashFS from NOR matched both signed payloads. The bootloader, both environment copies and the factory partition matched their pre-upgrade copies byte for byte.

The candidate started with its base packages. Restoring the eight previously selected optional packages from the signed catalog brought the installed inventory back to 123 packages, including the GPON driver, OMCI CLI, gateway services and IPTV. The active configuration and the saved GPON identity matched their pre-upgrade contents. Two differences in the 36-file backup were expected. The package manager refreshed its saved package list, and the OpenWrt boot scripts removed a one-time defaults file whose only command was `exit 0`. The factory-data reader advanced from 1-r19 to 1-r20, the GPON LuCI app from 34 to 35, and the port policy from 18 to 19.

The published source tree was also reconstructed from the pinned upstream revision and feeds. The verifier checked all 1,193 recorded build inputs after applying the port. The 13 upgrade tests passed. [Source reconstruction](source-validation.json)

After restoration, the GPON driver reached O1 with loss of signal on the disconnected port. A normal reboot through the original U-Boot preserved the configuration, all 123 packages and authenticated LuCI access over HTTPS. On both boots the local OMCI dump returned all 323 attributes across 45 instances. The optical worker advanced during each 15-second sample. The driver recorded zero initialization errors, recovery attempts and `ETIMEDOUT` events. Each boot did log an initial 200 ms wait for `PONIC_INITRDY`. A later check observed the bit set. The NOR controller reported no program fault or readback mismatch. The writable overlay had 680 KiB free out of 1,664 KiB after the warm reboot. [Physical installation and warm reboot](physical-installation.json)

The saved settings enable optical startup, so the next physical test can begin with ONU-ID assignment, ranging to O5 and OMCI provisioning on the operator’s line. The saved WAN has no protocol selected. A separate test of routed Internet access requires PPPoE credentials and the service VLAN if the operator uses one. Live service traffic and downstream isolation by GEM before hardware NAT remain open.

## Observing optical registration

The [workstation observer](../../tools/observe_fibre.py) samples optical health and state changes over a single SSH connection. It records the number of OMCI instances in each class before and after the window. It also measures changes in the reply-attempt counter and the optical network interface counters. An installed GEM route and an increment in an interface counter are separate observations. The interface counters cannot attribute an individual packet to a particular GEM or establish that the OLT received it.

From a workstation with Python 3 and Paramiko, start the observer over Ethernet before connecting the optical line. Supply the router address and a known-hosts file containing its verified SSH key. The observer announces when it has collected its baseline. It samples for four minutes by default and reports how long O5 held at the end of the window.

```sh
python3 tools/observe_fibre.py --host 192.168.1.1 --known-hosts ~/.ssh/known_hosts --output first-fibre.json
```

On the disconnected HG1 the observer recorded seven O1 samples in 12.21 seconds. Both inventories contained 45 instances across 15 ME classes. The driver reported no OMCI reply attempts and the optical interface carried no packets during this interval. [Observer baseline](first-fibre-observer.json)

The [timeout classifier](classify_optical_timeouts.py) recognizes driver stage messages that omit the numeric error as well as MIPS `ETIMEDOUT` (`-145`). It counts retries and advisory readiness waits separately. Both candidate boots contained one advisory wait followed by readiness, with zero observed optical timeouts and zero startup retries. The warm-boot kernel ring agreed with the serial trace. [Serial and kernel log counts](optical-timeouts.json)

The driver also ran for 600 seconds on the installed candidate with the optical port disconnected. All eleven samples showed O1 with LOS, a ready driver and zero recovery attempts. The worker advanced by 9,008 iterations and completed 181 diagnostic sampling cycles. The overlay remained at 680 KiB free. The NOR readback matched the candidate before and after the observation. [Physical optical stability samples](physical-optical-soak.json)

## Optical diagnostics in LuCI

The optional LuCI package from source revision `64087a9` reports the driver’s signed MIPS error code. A timeout appears as `ETIMEDOUT (-145)`. The GPON page shows a pending network-interface reset while it is active and retains the count of departures from O5 after re-registration. It distinguishes a current fault, an immediate cold-restart error and a later recovery attempt. Historical errors stay visible after successful recovery. Six view tests and 25 RPC tests exercise these fields, including operation with an older driver.

OpenWrt Software installed the signed package update on the candidate SquashFS in Malta. Of the 119 guest packages, only `luci-app-hg1` advanced from 35 to 36. The pre-existing test identity and network configuration survived the post-install hooks. Reconstruction verified all 427 port files and the 1,193 recorded build inputs. Three build inputs changed from the signed firmware, all in the standalone LuCI package. [Emulated Software upgrade](malta-luci-upgrade.json) · [Source verification](luci-source-verification.json)

The physical HG1 verified the package with its installed APK trust key. After installation, all 123 package names and 18 checked configuration files were intact. The device kept the same boot ID, the optical worker continued to run in O1, and authenticated LuCI remained available. The JavaScript served by the router over HTTPS matched the tested asset. The writable overlay had 668 KiB free after this update. [Physical package upgrade](physical-luci-upgrade.json)

## Split multicast VLANs

The signed r11 IPTV package failed twice during activation in a Malta guest. Repeating the same `tc filter replace` command on an existing `matchall` drop rule returned `EEXIST`. The service treated this response as an installation failure and could remove the working filters during a reload. The physical HG1 kernel reproduced the same response for both ingress and egress on two empty software bridges.

The r12 service reuses a drop rule only when its recorded interface, classifier and action match. It installs the drop rules before redirecting multicast traffic, preserves unrelated filters and serializes changes to the rules. When the data VLAN changes, it retains the old rules until the new set is ready. The original split-VLAN proxy configuration and the operator’s service VLANs remain user settings in OpenWrt.

The first physical test left one empty, down scratch bridge because the kernel ignored its creation-time alias. Its creation time and interface state identified it, and it was removed. The second test used an explicit interface index and group. It verified the filter cookies, duplicate-filter behavior, stable action indices, and retention of an unrelated rule. The final interface inventory matched the baseline. Both bridges stayed down and had no addresses or ports. [Physical classifier checks](physical-iptv-filters.json) · [Package source reconstruction](iptv-source-verification.json)

Two independent MIPS Malta boots exercised the exact candidate SquashFS and the signed r12 packages with separate virtual provider and LAN links. The LAN client joined the group. The simulated provider received the IGMP membership report on VLAN 60, then sent 24 distinct UDP multicast datagrams on VLAN 70. All 3,672 bytes reached the untagged LAN with a matching payload digest. Separate captures showed the IPv4 TTL decreasing from 8 to 7. The provider also sent 24 unicast controls on VLAN 70. The ingress drop counter increased by 24 and none arrived at the receiver. [Dataplane results and second boot](iptv-dataplane.json) · [Independent LAN and provider captures](malta-iptv-packet-capture.json) · [Reproducible MIPS test](../../tools/qemu_iptv_dataplane.py)

A guest running r11 with an active two-VLAN profile upgraded both packages through APK. Its saved profile matched byte for byte after the upgrade, and the proxy resumed with both multicast interfaces. Concurrent start and reload requests preserved the three filter actions and HTTPS access. [Live service package upgrade in Malta](malta-iptv-service-upgrade.json)

A second lifecycle test used a 1,664 KiB emulated JFFS2 overlay. Removing the IPTV package freed the VLANs for direct bridging. Reinstalling the package respected that bridge until the VLANs were available again. A factory reset retained both r12 packages, restored their packaged defaults and left IPTV inactive with LuCI reachable. All 15 checks passed. [Installation, removal and factory reset](malta-iptv-lifecycle.json)

The physical unit installed the signed gateway and IPTV packages after the guest tests passed. Its saved profile had IPTV disabled and stayed disabled. LuCI accepted an authenticated login, all 18 checked configuration files matched the pre-upgrade copy, and the firmware kept its boot ID and O1 optical state. All 123 packages remained installed. The overlay reported 660 KiB free at this check. [Physical service package upgrade](physical-iptv-upgrade.json)

## Package installation and factory reset

The Ethernet base installed all eleven optional packages on a 1,664 KiB emulated JFFS2 overlay. The nine userspace packages ran their installation scripts. The two kernel packages skipped their scripts because the Malta guest uses a different kernel. The SIP NAT kernel package depends on the gateway service package, so the test installs that dependency first. A LuCI HTTPS request, an RPC lookup and the service startup links confirmed that the userspace hooks had taken effect before reset.

The guest saved a new root password, enabled the optical, voice and IPTV profiles, changed the hostname and edited the OMCI configuration. With 16 KiB free it requested a factory reset through `firstboot -y` and rebooted. All eleven package versions survived. The optical module file and compressed SIP executable retained their original hashes. The root password returned to the image default, the three services returned to their disabled settings and LuCI responded over HTTPS. The reset reclaimed the test file and restored free space to 644 KiB. This reset ran on a disposable overlay. [Package retention and reset results](malta-userspace-hooks-reset.json)

## PPPoE with an independent bridged VLAN

The candidate terminated a dual-stack PPPoE session on VLAN 20 and delegated a LAN IPv6 prefix while bridging VLAN 400. A simulated provider interruption forced a redial and assigned a new /56. Across both sessions and the outage, all 192 nominated Ethernet frames retained their original tags and contents. None of the 36 exclusion probes crossed. The IPv6 client retained its source address at the provider and accepted a new inbound TCP connection only while its narrow firewall rule was installed. [PPPoE, prefix delegation and bridge captures](../pppoe-ipv6-bridge-20261122/)

## Voice service over a dedicated VLAN

In the proxy configuration, a simulated handset registered and completed a SIP call through the packaged `siproxd`. The LAN and provider captures contained the REGISTER exchange, INVITE with its 200 response, ACK and BYE with its 200 response. The receiving endpoints each obtained all 24 distinct PCMU frames (3,840 bytes of audio per direction). The provider link carried VLAN 40, the handset link carried untagged frames and a packet from a second provider-side address stayed off the LAN. [Proxy call and media](sip-proxy.json)

In the NAT configuration the SIP helpers rewrote the media endpoints in both the offer and the answer. A distinct 172-byte RTP datagram reached each peer at the translated address and port. A second provider-side address could not inject audio into the exchange. Removing the optional package removed its firewall listener and kept the saved voice profile. The guest used its Malta kernel's SIP helpers for packet processing. [SIP NAT and media forwarding](malta-sip-nat.json)

The signed HG1 modules were checked separately against the installed kernel and loaded from tmpfs on the physical board. Both `nf_conntrack_sip` and `nf_nat_sip` reached `Live`. This kernel requires a reboot to remove a loaded module. The original bootloader started the candidate again and SSH with the writable overlay returned by 102.2 seconds. Authenticated LuCI, the saved identity, 16 configuration files, 123 packages, both firmware extents and four protected partitions passed their post-boot checks. The optical driver returned to O1 with LOS and recorded zero timeouts or retries. A provider call over GPON remains a field test. [Kernel ABI](physical-sip-module-abi.json) · [Physical module load and restart](physical-sip-module-load.json)

## Installing a service through the Ethernet package feed

With an isolated HTTP server on the management link, LuCI's Software backend read the signed catalog, listed the IPTV package and installed it by name. The package manager also downloaded the matching gateway dependency and ran the installation scripts. The IPTV profile started disabled and the optical packages remained absent. The guest then installed the OMCI CLI by file, rebooted and restored its factory settings. LuCI responded over HTTPS after the reset. The feed matched all 129 files in the published package archive. The first emulation attempt exposed an HTTP forwarding limitation after the index request. The completed test opens a fresh loopback connection for each APK download. [Software backend and reboot checks](malta-luci-software-feed.json)
