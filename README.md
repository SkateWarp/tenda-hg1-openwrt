# OpenWrt for the Tenda HG1

This repository contains standalone OpenWrt packages, explicit platform patches and a reproducible build procedure for the Tenda HG1, an RTL9602C/RLX5281 GPON ONT with 32 MiB RAM and 8 MiB NOR. It uses an OpenWrt SNAPSHOT from OpenXpon commit `17e9e8348e529798e09430a290796ec37ebb1290`, with Linux 6.18.63. The running revision is `r0-17e9e83`; this is not a numbered stable OpenWrt release. The image retains the original U-Boot binary and provides PPPoE routing, NAT, DHCP and firewall4, service-VLAN passthrough and translation, per-unit optical initialization and persistent configuration. Official LuCI is the primary HTTPS administration interface.

The firmware is a candidate for hardware qualification. No HG1 is connected to this development environment. Compilation and local tests do not establish physical boot, optical power, O5/OMCI, Internet connectivity, power-loss recovery or sustained ASIC performance. Hardware acceleration remains experimental and disabled by default.

## Firmware behavior

LuCI exposes the standard interfaces, DHCP, DNS, firewall, port forwarding, system, password, backup and upgrade pages. The HG1 overview visualizes the GPON–HG1–Ethernet connection, live state where available, and directional VLAN paths with separate outer and inner tags. It distinguishes configured rules, their last application and VLANs observed by the driver; unavailable information remains unknown. The layout supports light and dark themes and narrow screens. The HG1 application also adds router/passthrough selection, acceleration preferences, GPON identity and optical status, telemetry settings and VLAN translation. The optional legacy Mongoose service is disabled by default and uses a separate port. The device generates its HTTPS certificate and key on first boot. [The LuCI guide](overlay/tools/tenda-hg1/LUCI.md) describes setup and configuration.

The following screenshot comes from the actual image running in the QEMU software test. Its VLAN values are synthetic test settings. Optical information remains unavailable because the emulator has no GPON hardware.

![HG1 overview in LuCI, showing pending VLAN translation and separate optical and WAN state](reports/qemu-luci/hg1-overview-dark.png)

Router mode terminates PPPoE on `gpon0` or a service VLAN and serves a private LAN. IPoE/DHCP and IPv6 configuration are available as well. PPPoE keeps the lower Ethernet device at MTU 1500 and the PPP payload at 1492, avoiding an inherited lower-device setting that reduced the negotiated PPP MTU to 1484. This is ordinary routing with NAT; half bridge is not an implemented mode.

Passthrough mode carries the service VLANs delivered to this ONU between GPON data and Ethernet without configured tag translation. It disables the logical WAN interfaces, including any VLAN device retained from a previous PPPoE session, together with DHCP and router advertisements and blocks upstream access to local management through an nft bridge input rule. The available forwarding path uses the CPU bridge. It does not obtain traffic assigned to other ONUs or claim complete ASIC bridge offload.

[VLAN translation](overlay/tools/tenda-hg1/VLAN-TRANSLATION.md) provides ordered, directional rules for outer retagging, tag removal, inner retagging and QinQ encapsulation. It preserves existing PCP/DEI during VID changes and supports several customer VLANs inside a common outer service. These rules operate on the common delivered Ethernet path used by VEIP and PPTP Ethernet UNI services; real OLT qualification remains outstanding for both. Translation temporarily forces the CPU path and suppresses the saved offload preference. The provider-facing OMCI service VLAN can be configured separately from the local WAN VLAN.

The [OMCI VLAN model](overlay/tools/tenda-hg1/OMCI-VLAN-MODEL.md) corrects PPPoE/EAPOL filters, preserves extended protocol criteria and the fixed DSCP mapping, and handles 67 rows per instance with atomic capacity failures. The new [service policy](overlay/tools/tenda-hg1/OMCI-SERVICE-POLICY.md) resolves typed GEM, bridge, priority-mapper and VEIP/PPTP relationships into an immutable snapshot. A portable packet interpreter exercises upstream treatment, all nine downstream modes and ME 84 filtering. The firmware exposes the compiler and a read-only diagnostic, while LuCI shows direction, allocation and mapped priorities. NIC integration remains unfinished: a provisioned path is explicitly marked as having no installed policy, and unused execution entry points are removed from the final kernel by the linker.

The [receive boundary correction](overlay/tools/tenda-hg1/RX-INGRESS.md) uses the RTL9602C descriptor source to separate LAN, GPON data and OMCI. A LAN frame can no longer select OMCI or the WAN endpoint through its contents or destination address, and a missing WAN endpoint cannot send GPON traffic into LAN. The driver checks errors before OMCI delivery and snapshots metadata after the DMA ownership barrier. Its receive stream field now follows the exact stock HG1 evidence, but the raw index is not yet a resolved GEM service identity.

The optical runtime uses the unit's own validated RTL8290B parameters, serializes register access and supervises FSU, cached diagnostics, thermal events and upstream allocations. Faults stop the attempt and require reboot. Events are polled because a native GPIO interrupt domain is not implemented. Electrical inhibition, timing and optical output still require measurement on the actual board.

Configuration uses a dedicated 1 MiB JFFS2 overlay. The preinit hook checks that the root is writable even when fstools reports success and attempts a checked RAM fallback if it is not. The interface distinguishes persistent JFFS2 from temporary storage. The image includes no foreign calibration, private GPON identity, default password, firmware dump or private signing key.

## Modular updates

The [HG1 package feed](packages/) contains `luci-app-hg1`, `tenda-hg1-port-policy` and `ont-mongoose`. They provide the interface, UCI network policy, VLAN operations and optional telemetry application without modifying LuCI's source. Existing upstream edits are isolated in [four patch groups](patches/); new board and driver sources remain additive files. There are 43 modified and nine removed upstream files, including compatibility adjustments for the pinned kernel. Reorganizing those changes does not eliminate their maintenance cost.

The firmware includes APK and LuCI's System → Software page. Matching signed APKs can update the applications without replacing the firmware image, while preserving saved configuration. A complete matching package set and signed index accompany the release. The [modularity guide](overlay/tools/tenda-hg1/MODULARITY.md) explains the package boundaries, updates, signing and the 1 MiB writable-storage limit. Platform and kernel changes still require a matching firmware update, and the optical integration in `gpon-provision` retains a small upstream integration patch.

## Installation and recovery

The `hg1-stock-single-v2` layout protects the original bootloader, environments and factory data below `0x76000`. Kernel `k0` occupies `0x076000..0x280000`, SquashFS `r0` occupies `0x280000..0x700000`, and JFFS2 occupies `0x700000..0x800000`.

Initial installation uses `hg1-stock-migration.bin` through the original U-Boot console. It writes only from `0x76000`, requires backups from the actual unit and changes the boot environment without replacing the loader binary. It must never be written at offset zero or uploaded through the stock Tenda web updater. [Generated installation instructions](reports/STOCK-UBOOT-INSTALL.txt) provide the current lengths, hashes, CRCs and commands.

`hg1-sysupgrade.bin` is intended only for devices already using the complete v2 layout. It validates the board, all seven partitions and payload hashes, writes rootfs before kernel from RAM and checks readback. Normal updates preserve the entire overlay; `-n` resets it after verification. Migration replaces the stock two-slot layout with one image, so an interrupted update can require console recovery. A Verified Git commit is not a firmware signature interpreted by U-Boot.

Candidate artifacts are distributed through the repository's [private releases](https://github.com/SkateWarp/tenda-hg1-openwrt/releases). The source archive, binary manifest and detached signatures identify each delivery independently of later source changes.

## Building

Use Linux with the [OpenWrt build prerequisites](https://openwrt.org/docs/guide-developer/build-system/install-buildsystem) and a new destination directory:

```sh
gh repo clone SkateWarp/tenda-hg1-openwrt
cd tenda-hg1-openwrt
python3 prepare.py ~/hg1-build
cd ~/hg1-build
python3 tools/tenda-hg1/build.py build --jobs 12
python3 tools/tenda-hg1/build.py check
python3 tools/tenda-hg1/check_package.py
python3 tools/tenda-hg1/stock_install_notes.py
```

`prepare.py` fetches the pinned upstream commit, verifies and applies the explicit patch series, then copies the additive sources and standalone packages. It verifies the resulting files against the source manifest. It never overwrites an existing destination. The build prepares official LuCI and packages feeds at the revisions in `luci-feed.lock.json`; it refuses to overwrite an altered existing checkout. First-time preparation requires network access. Private firmware dumps are not required to build. Outputs are written to `artifacts/hg1/`. Local package keys and metadata can change artifact hashes between hosts, so the project does not promise identical binaries from independently configured environments.

## Validation

The current firmware build, manifest recheck and package checks pass. Its kernel is 1,402,344 bytes, rootfs 3,831,192 bytes, sysupgrade archive 5,243,135 bytes and migration payload 7,905,280 bytes. The 149 port tests include transaction rollback, optical reload, authenticated LuCI RPC validation and VLAN rule compilation. The unchanged optional Mongoose backend retains its 116 passing host checks from the preceding candidate. Optical runtime tests include 3,396 injected I/O faults under native sanitizers and big-endian MIPS component emulation; NOR and update logic also have protocol and failure-path tests. The GPON service-recovery laboratory executes 578 scenarios on native sanitizers and big-endian MIPS, including partial CAM installation, failed retirement, allocation zero and movement between service owners. [The recovery design](overlay/tools/tenda-hg1/SERVICE-RECOVERY.md) explains the ownership rules and synthetic-hardware limits. The ME 171 protocol tests add 14,900 assertions and 156 baseline exchanges per architecture, including capacity failures, sorted table reads, DSCP mapping and MIB Upload. The ONU context grows by 3,776 bytes on MIPS. The kernel corrections require a firmware update. The independently installable `luci-app-hg1` version 3 adds the typed service-path view and the bounded diagnostic parser; the network-policy and provisioning packages retain their existing versions.

The production service graph and policy tests pass 58,236 native assertions and 55,313 big-endian MIPS assertions, with 5,333 baseline exchanges on each architecture. The native run also executes the driver's diagnostic formatter. Packet interpretation passes 186,290 assertions across 34,566 scenarios per architecture, including mode-specific priority preservation, transformed defaults, protocol bounds and all ME 84 forwarding opcodes. The private policy snapshot measures 8,914 bytes and is never placed on the kernel stack. Unsupported legacy VLAN and learned-address-dependent operations remain blocked. These tests establish software behavior; flow ownership, in-flight DMA synchronization and automatic packet-policy publication still require integration. [The component report](reports/omci-service-policy.json) records the evidence and remaining limits.

The actual receive loop, flowcore helpers and production OMCI parser/store pass 265,458 assertions across 16,469 scenarios on each of native ASan/UBSan and big-endian MIPS. The predecessor fails the LAN-to-OMCI isolation case with a valid baseline Create. Coverage includes every source/control combination, all fourteen-bit length patterns, DMA publication, errors, ring wrap and unchanged QinQ bytes. These are executable software boundaries with modeled descriptors. The exact board's OMCI DMA length and MIC convention still need capture, and automatic per-service VLAN application remains unfinished. [The receive evidence report](reports/rx-ingress.json) records hashes and instruction addresses without redistributing private firmware bytes.

The exact HG1 kernel was attempted under QEMU. MIPSsim reaches `prom_init` and faults on unmodeled RTL9602C MMIO; Malta rejects a PROM overlap. The original BusyBox fails under QEMU-user on Lexra TLS. A separate Malta control kernel, using OpenXpon's TLS instruction handler, boots the actual HG1 SquashFS. The control test checks procd, netifd, uhttpd, rpcd, JFFS2 and both UCI and HTTPS certificate persistence across an orderly reboot. A separate browser run checks first-time password setup, real LuCI forms, authenticated access and saved settings across reboot. Two additional, explicitly synthetic checks render a service snapshot generated by the actual diagnostic formatter, with its hash recorded; the emulator has no OLT to supply that snapshot. The package test additionally uploads three signed upgrades through LuCI, rejects an unsigned APK and checks preserved configuration and installed versions after reboot. The network laboratory runs the actual MIPS networking programs with virtual interfaces and an isolated PPPoE server. It checks PPPoE/NAT, reconnection, all-service-VLAN passthrough and the installed translation actions. Each report records the exact rootfs hash and actual outcome; no emulated test qualifies the physical GPON, NOR or L34 devices.

The first additional service-view browser check failed because the laboratory interceptor did not match the slash in LuCI's grouped RPC URL, so no synthetic service response was supplied. The harness now matches that endpoint and records its injections. [The original report](reports/qemu-luci-fixture-first-attempt/README.md) is retained separately from the final run; no firmware code or timeout was changed to address it.

A network run of this image also reached the local-VLAN change with the laboratory AC's only PPP session slot still occupied. The AC had no LCP echo monitoring and repeatedly rejected the new discovery request. [The original failure](reports/qemu-network-session-first-attempt/README.md) remains available. The final harness records the AC's two-second echo interval and three-missed-reply limit, retaining one session and the same client deadline. This defines the test's server policy; it is not a guarantee about an ISP's session expiry.

During the preceding service-recovery release, the first package run timed out during an installed-version query after reboot. A diagnostic boot of its copied overlay and a separate full repetition passed with the same image and unchanged timeouts. [The original failure and follow-up](reports/qemu-package-timeout/README.md) remain available; the cause of that timeout is undetermined.

`verify_sources.py` checks a separately prepared tree against the source manifest and every source input recorded by the build, including the pinned feed files and symlinks. It verifies source reconstruction, not binary reproducibility.

[The result summary](reports/result-summary.json), [build manifest](reports/build-manifest.json), [recheck](reports/recheck-summary.json) and [package check](reports/package-check.json) identify the current artifacts. Historical reports remain explicitly scoped to their original revisions. [QEMU testing](overlay/tools/tenda-hg1/QEMU.md) documents commands, substitutions and limitations.

## Design and provenance

The [port guide](overlay/tools/tenda-hg1/README.md), [optical and persistence design](overlay/tools/tenda-hg1/OPTICS-PERSISTENCE.md), [datapath description](overlay/tools/tenda-hg1/DATAPATH.md) and [kernel adaptation](overlay/tools/tenda-hg1/KERNEL-6.18.63.md) explain the implementation. [Reference ports](overlay/tools/tenda-hg1/REFERENCE-PORTS.md) records the comparison with OpenXpon, Galachip, PONWRT, Airoha, ODI and blogic/omcid, including exact public revisions and the limited scope of saved private Airoha files. The newly supplied Peter-Pon preview is recorded separately from an implementation review, since its firmware source is still pending publication.

[The standards review](overlay/tools/tenda-hg1/STANDARDS-REVIEW.md) records the selected G.984.3/G.988 clauses and amendments, G.984.2 optical scope, historical IEEE OAM/MPCP reference, and G.Sup46/TP-247 checklist. It distinguishes the tested service graph and packet interpreter from unfinished NIC installation, activation timing and physical qualification. The current IEEE consolidated text remains inaccessible; neither standards conformance nor BBF certification is claimed.

Documentation is maintained in English prose. Historical machine reports and captured logs retain their evidence scope. Original licensing and attribution remain in each source file; this repository does not redistribute private calibration or vendor firmware dumps.
