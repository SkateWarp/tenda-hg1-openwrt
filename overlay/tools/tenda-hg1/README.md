# Tenda HG1 OpenWrt port

[Receive boundaries](RX-INGRESS.md) documents the RTL9602C ingress correction, exact-stock descriptor evidence and executable LAN/PON/OMCI isolation tests.

This directory contains the board adaptation, build checks and local test tools for the Tenda HG1. The port uses OpenXpon commit `17e9e8348e529798e09430a290796ec37ebb1290`, Linux 6.18.63 and the `realtek-luna/taroko` target with the Lexra toolchain corrections. The board has an RTL9602C/RLX5281, 32 MiB RAM and 8 MiB NOR. The original U-Boot binary is retained.

The current image remains a development candidate. The connected HG1 has booted Linux and the full OpenWrt userspace from RAM, with NOR writes compiled out. Ethernet and LuCI have been tested. Its first optical start completed cold configuration and then stopped on a laser-power GPIO readback failure. Fibre is not connected; optical registration, physical persistence, power interruption recovery and ASIC performance remain unqualified. [Optics and persistence](OPTICS-PERSISTENCE.md) describes the implementation and its limits.

## Networking

Router mode terminates PPPoE on a service VLAN and provides a private LAN, DHCP, routing, NAT and firewall4. IPoE/DHCP and IPv6 configuration are also available. PPP creates its dynamic IPv6 interface, while IPoE uses an explicit DHCPv6 interface. The [PPPoE half bridge](DATAPATH.md#pppoe-half-bridge) offers the negotiated IPv4 address to one Ethernet client through DHCP.

Passthrough mode joins GPON data and Ethernet in a bridge without VLAN filtering. Local DHCP and router advertisements are disabled, and an nft bridge input rule prevents upstream traffic from reaching local management. The driver policy preserves tags, PCP/DEI and multicast. This applies to service traffic delivered to this ONU's GEM ports, not to arbitrary traffic elsewhere on the PON.

The [OMCI VLAN model](OMCI-VLAN-MODEL.md) retains and validates OLT-provided rules, with protocol tests for defaults, capacity, PPPoE filters and DSCP mapping. The [typed packet policy](OMCI-SERVICE-POLICY.md) now applies supported rules in the NIC with confirmed resource owners. [Downstream service owners](DOWNSTREAM-SERVICES.md) are installed independently of upstream allocations in automatic mode. Complete bridge behavior, resource selection in manual/passthrough mode and physical qualification remain open.

[Shared allocations](SHARED-ALLOCATIONS.md) describes how multiple GEM services retain independent queue ownership on the same T-CONT, including primary WAN changes and failed hardware operations.

The [VLAN translation page](VLAN-TRANSLATION.md) configures explicit rules in both directions, including QinQ outer removal and inner retagging. These rules operate on the delivered GPON Ethernet path independently of VEIP or PPTP Ethernet UNI association. They force the tag-preserving CPU path and temporarily suppress flow offload.

Processing can use the normal CPU path, software flow offload or the experimental RTL9602C L34 backend. Hardware offload is disabled by default. [Datapath design](DATAPATH.md) explains its supported flow shapes, the ASIC's 16-bit remote discriminator and the evidence still required in both directions. A failed live policy change restores configuration, driver policy and management protection; an incomplete restoration leaves networking stopped.

Official LuCI is the primary HTTPS interface. Standard pages configure interfaces, DHCP, DNS, firewall, port forwarding and system administration; the HG1 pages add operating mode, offload, optical identity and telemetry. [LuCI configuration](LUCI.md) explains the controls and persistence. The optional Mongoose 7.23 application is disabled by default and uses a separate port. No stock SDK library, default password, private GPON identity, foreign calibration or private signing key is included. The dedicated 1 MiB JFFS2 overlay stores configuration. The UI reports whether that volume is actually writable; the preinit hook checks the root mount and attempts temporary RAM storage if persistent mounting fails.

## Image layout and installation

The `hg1-stock-single-v2` layout places `k0` at `0x076000` with capacity `0x20a000`, `r0` at `0x280000` with capacity `0x480000`, and `rootfs_data` at `0x700000` with capacity `0x100000`. It ends at `0x800000`. The bootloader, both environments and factory data keep their original locations and are read-only in Linux.

Initial migration uses the original U-Boot console and requires checking the unit's bootloader and making backups first. `hg1-stock-migration.bin` starts at flash offset `0x76000`; it must never be written at offset zero or uploaded to the stock Tenda web updater. `hg1-sysupgrade.bin` is for a device that already uses this layout. Migration replaces the stock two-slot arrangement with one image, so interrupted installation can require console recovery. Verified Git commits are not bootloader firmware signatures.

## Building and checking

Use a dedicated Linux checkout with the OpenWrt build prerequisites. The build command intentionally replaces `.config` and `env/kernel-config` with the saved HG1 profiles. Dependencies use the hashes supplied by the pinned source tree. The build prepares the exact official LuCI and packages revisions in `luci-feed.lock.json` and rejects altered existing feed checkouts; first-time preparation requires network access. Private dumps are not required to build an image.

```sh
python3 tools/tenda-hg1/build.py build --jobs 12
python3 tools/tenda-hg1/build.py check
python3 tools/tenda-hg1/check_package.py
python3 tools/tenda-hg1/stock_install_notes.py
```

Outputs are written to `artifacts/hg1/`. The build manifest records source and binary hashes and requires a completed build, stable inputs, matching staged sources, valid uImage/LZMA/SquashFS payloads, the expected DTB, effective configuration and complete module dependencies. The separate `check` operation rejects stale or changed artifacts. A passing report establishes these local checks only.

IPv6, bridge and AF_PACKET are modules loaded before netifd. VLAN and the GPON/Ethernet core remain built in. The image uses size optimization globally while retaining the driver's performance options with `HG1_SMALL_KERNEL=n`. It includes APK and LuCI package management for matching signed application updates. Wi-Fi, CWMP and telnet remain excluded. The package boundaries and update procedure are described in [MODULARITY.md](MODULARITY.md).

## Testing and evidence

```sh
python3 -m unittest discover -s tools/tenda-hg1 -p 'test_*.py' -v
python3 package/network/services/ont-mongoose/tests/test_port.py
shellcheck package/utils/tenda-hg1-port-policy/files/hg1-network
```

The logic tests compile the actual shared code with ASan/UBSan and as big-endian MIPS executables under QEMU. Policy tests inject failures through temporary service adapters and check ordering and restoration. The Mongoose tests use the actual C backend with explicit host fixtures. [QEMU testing](QEMU.md) distinguishes the unsupported physical HG1 kernel from the real HG1 userspace running on a separate Malta control kernel.

`network_lab.py` tests the host stack in private network, mount and PID namespaces. `qemu_network_lab.py` instead runs netifd, pppd, dnsmasq and nft from the HG1 rootfs, with a substitute kernel and virtual network devices. Neither exercises GPON optics or the ASIC. Their reports identify omitted checks instead of treating them as successful.

The dated update, optical audit, GPON profile, calibration port and kernel review documents retain historical evidence. Their image sizes, A/B layouts and build status do not automatically describe this revision. Current results are recorded in the artifact directory and the private repository's release reports. [Reference ports](REFERENCE-PORTS.md) records which external designs were inspected and how they influenced this port.
