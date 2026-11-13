# Reference ports and design decisions

This review compares architecture, recovery and testing decisions across ONT ports. Register layouts, calibration and boot chains remain specific to each SoC and board. Similar functions do not make their drivers or installation images interchangeable.

## Direct base and comparison sources

[OpenXpon at `17e9e8348e529798e09430a290796ec37ebb1290`](https://github.com/alphaonex86/openwrt/tree/17e9e8348e529798e09430a290796ec37ebb1290) is the direct source base for the HG1 port. Its Luna/Taroko target provides Ethernet, L34 and GPON support, and its virtual Malta target supplies the Lexra TLS instruction handler used by the control kernel. Original licensing and attribution remain with the files. The virtual target does not emulate the HG1 ASIC.

[Galachip at `2d70e38661b552e9f146a3814c34725411ee08eb`](https://github.com/AliLostInTheDark/openwrt-galachip/tree/2d70e38661b552e9f146a3814c34725411ee08eb) was reviewed through its README, target documentation and upgrade script. Its GC1601 ARMv5TE ONU provides a hardware bridge, OMCI recovery and host tests of driver functions. These are useful examples of separating OMCI control from subscriber traffic, retaining state across outages and validating installation preconditions. A working bridge on that platform does not establish HG1 PPPoE/NAT or justify copying its registers.

[PONWRT at `d9dd3a49f7bb7661c01e9c57c9e2aac2a1114b3e`](https://github.com/pbs05/ponwrt/tree/d9dd3a49f7bb7661c01e9c57c9e2aac2a1114b3e) was reviewed through its README and the AN7581 upgrade implementation. That path checks the board, FIT image, UBI volumes and factory data. The HG1 adaptation follows the same principle of validating the actual board and storage contract, using NOR, legacy uImage and the original U-Boot rather than Airoha's NAND/UBI/FIP layout.

The [private Airoha OpenWrt repository](https://sirherobrine23.com.br/airoha/openwrt) and [Airoha kernel](https://sirherobrine23.com.br/airoha/kernel) were available through previously saved local README and Makefile copies. The target file describes a 6.18 platform with `xpon-agent`. Automated Firefox access failed before opening the session during this review, so those files establish target organization only. No fresh complete private-driver review or unverified commit is claimed. The provenance report records the local copies' hashes.

The original ZIP's ODI work supplied PPPoE laboratory methodology and explicit limits around identity NAPT and bidirectional offload. Its ODI base is `04e4d3f3422ca1ee3393f8c1b1006be059ceb6da`. The HG1 implements a router with NAT; the ODI half bridge is not substituted for that requirement. The new system laboratory runs the HG1 MIPS userspace itself.

[blogic/omcid at `0c2eaa0b03a0261a3d12ca6f6d59f6d1926cfdab`](https://github.com/blogic/omcid/tree/0c2eaa0b03a0261a3d12ca6f6d59f6d1926cfdab) separates its GPL-2.0-only OMCI daemon from LGPL-2.1-only Linux application and OpenWrt backend libraries. Its observed-state reconciliation, allocation swaps, VEIP/UNI model and extended VLAN decoder inform the review of HG1 service recovery and future modular OMCI support. The five distribution-backend host tests pass locally. The full daemon and Linux application suites have not been executed. They require libpon and a Linux PON generic-netlink interface that this pinned Realtek target does not expose. No replacement daemon is installed in the HG1 image. [Service recovery](SERVICE-RECOVERY.md) records the concrete driver changes, tests and remaining integration work.

The documentation follows the concise project introduction and separate build guidance used by [OpenWrt](https://github.com/openwrt/openwrt/blob/main/README.md), with hardware scope and test limitations made explicit as in [odi-oss](https://github.com/AndreZiviani/odi-oss/blob/main/README.md). This is an editorial reference, not an assertion that either project's support claims apply to HG1.

## Changes informed by the review

[Peter-Pon's preview](https://metal-stress.github.io/peter-pon-falcon/) was reviewed on 12 November 2026 as a design reference for OMCI relationship diagrams, requested-versus-installed QoS and OpenWrt-native configuration. Its [source repository](https://github.com/metal-stress/peter-pon-openwrt-falcon/blob/main/README.md) currently contains a publication notice, not the firmware implementation. No code, measurements or conformance claims were adopted. Its FALC ON-specific CPU, flash and SFP changes cannot establish RTL9602C behavior. The next source review should examine policy ownership, replay coverage and module boundaries against the HG1's existing tests.

Recovery is checked through observable state. Fstools can return zero after `mount_overlay` fails, so the HG1 hook now verifies a writable root overlay before accepting persistent mounting. It tries RAM fallback when needed and verifies that mount too. Nine preinit tests cover false success, explicit failure, healthy JFFS2, first boot, argument forwarding and exclusion of other boards. A RAM mount is never reported as persistence.

The OpenXpon `CONFIG_MIPS_LXC0_TP_EMULATE` handler recognizes `mflxc0 $3,$8` and returns the thread pointer. This permits the original HG1 libc and programs to execute on Malta. `qemu_control.py` builds a separate MIPS32r1 kernel, while `qemu_network_lab.py` exercises PPPoE/NAT and bridging in isolated networks. The original SquashFS is not replaced, and the control kernel is never included in an installable image. JFFS2 on a private file tests configuration behavior, not physical NOR or power interruption.

The update path retains original U-Boot and protects flash below `0x76000`. It checks all seven partitions, payload hashes and readback. PONWRT's checks inform the review of those preconditions without importing its layout. Initial migration still requires the actual HG1 bootloader revision and console recovery to be checked.

Acceleration requires evidence in each direction. Programmed L34 entries, an offload flag or increasing transmit counters do not prove receive acceleration. Hardware mode remains experimental and disabled by default pending TCP/UDP tests, session/IP/MAC changes, PADT, fiber loss and GEM reprovisioning. The available transparent bridge forwards through the CPU; Galachip's accelerated bridge is not evidence of complete HG1 bridge offload.

## Reproducible evidence

Reports retain the real image, control kernel and configuration hashes, plus commands and serial logs for each QEMU boot. Test addresses and credentials are synthetic. No private calibration, GPON identity or signing key is published. Compilation, injected-failure tests, target userspace execution and physical qualification are separate forms of evidence. Physical qualification remains outstanding because the HG1 is not connected.
