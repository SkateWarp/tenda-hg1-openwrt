# OpenWrt for the Tenda HG1

This repository contains the Tenda HG1 board support, standalone OpenWrt packages and a reproducible source preparation procedure. The HG1 uses an RTL9602C/RLX5281 processor, 32 MiB RAM and 8 MiB NOR. The base is [alphaonex86/openwrt (OpenXpon)](https://github.com/alphaonex86/openwrt/tree/17e9e8348e529798e09430a290796ec37ebb1290), pinned to `17e9e8348e529798e09430a290796ec37ebb1290`, with Linux 6.18.63. Its OpenWrt revision is SNAPSHOT `r0-17e9e83`, rather than a numbered stable release.

The image retains the original U-Boot and provides the OpenWrt networking stack, official LuCI over HTTPS, persistent configuration and a per-unit optical initialization path. It is a development candidate. The connected HG1's original U-Boot has been restored. Linux 6.18.63 and the complete OpenWrt userspace now run from RAM with NOR writes compiled out. HTTPS LuCI, authentication, the standard administration pages and signed application upgrades have been tested on that board. [The physical userspace report](reports/physical-userspace-20261113/README.md) records the initial RAM system. [The fifth RAM diagnostic](reports/optical-events-20261113/README.md) located a GPIO0 readback transition across event register `0x385`, before optical readiness was published. [The original-driver comparison](reports/stock-driver-trace-20261113/README.md) observed the same transition under Linux 2.6.30.9 with successful module initialization and the original GPIO29 interrupt setup. Pin function, readback semantics and the cause of the transition remain unresolved; the modern activation check still stops on its mismatch. The board has returned to the unchanged application 7 userspace in RAM with preserved configuration and optical startup disabled. The unit has no connected fibre. Flash installation, optical registration, encrypted traffic, power-loss recovery and sustained performance remain separate qualification steps. Hardware acceleration is experimental and disabled by default.

## Network and administration

Router mode terminates PPPoE on `gpon0` or a local service VLAN and provides routing, NAT, DHCP and firewall4. IPoE/DHCP, static addressing and IPv6 settings are also available. PPPoE keeps its lower Ethernet device at MTU 1500 and the PPP payload at 1492. Half bridge is not an implemented operating mode.

LuCI supplies the standard interface, DHCP, DNS, firewall, port forwarding, system, password, backup and upgrade pages. The application adds a top-level GPON menu with Connection overview, Identity and optics, Internet connection, VLAN translation and Telemetry. Standard network administration remains in Network. The visible labels describe the task without naming the board model. The overview separates GPON registration, WAN connectivity, optical measurements and storage state. It shows directional VLAN paths and preserves unavailable values as unknown. The layout follows the installed theme and adapts to narrow screens. [The LuCI guide](overlay/tools/tenda-hg1/LUCI.md) explains these controls.

![The GPON menu on the physical test unit running from RAM](reports/physical-userspace-20261113/gpon-menu-desktop.png)

The screenshot shows the actual physical RAM session with application version 6. The recovery banner correctly identifies temporary storage. GPON remains at O1 and optical measurements are unavailable; no fibre or OLT connection is represented.

Passthrough carries the service VLANs delivered to this ONU between GPON data and Ethernet, preserving tags when no translation is configured. It disables the local WAN, DHCP and router advertisements, retires the former WAN VLAN device and blocks management access from GPON. Ethernet management and the saved router configuration remain available. Forwarding uses the CPU bridge; it neither obtains other ONUs' traffic nor establishes complete ASIC bridge offload.

[User VLAN translation](overlay/tools/tenda-hg1/VLAN-TRANSLATION.md) supports ordered rules for outer retagging, tag removal, inner retagging and QinQ encapsulation in each direction. VID changes preserve existing PCP/DEI. Several customer VLANs can share an outer service VLAN. These operations use the delivered Ethernet path for both VEIP and PPTP Ethernet UNI services and keep traffic on the CPU.

## Automatic OMCI treatment

Automatic router mode now connects the [typed OMCI policy](overlay/tools/tenda-hg1/OMCI-SERVICE-POLICY.md) to actual WAN transmit and PON receive processing. The compiler follows GEM, bridge, priority-mapper and endpoint references, then evaluates VLAN operations and supported ME 84 filters in the required order. Upstream packets select a confirmed GEM owner; downstream packets use the wire GEM recovered from confirmed receive bindings. Numeric GEM zero is supported through an auxiliary owner. A missing, conflicting, locked or unsupported route remains closed.

LuCI offers automatic endpoint selection, VEIP or Ethernet UNI. Automatic selection prefers a usable VEIP; multiple instances of the selected class are rejected as ambiguous. Installation is reported separately for upstream and downstream. A provisioned service is not shown as active solely because its MIB relationships are complete, and an installed policy does not prove measured traffic.

Manual operation, passthrough and enabled user translation bypass automatic NIC treatment so that the same frame is not transformed twice. Automatic OMCI policy inhibits L34 hardware offload because the current hardware rules cannot represent its complete filters and treatments. Software flow offload still traverses the NIC policy. Manual router mode retains the experimental hardware option with the restrictions in [the datapath guide](overlay/tools/tenda-hg1/DATAPATH.md).

[Downstream resources](overlay/tools/tenda-hg1/DOWNSTREAM-SERVICES.md) are now installed without requiring an upstream allocation. This includes a supported bidirectional route waiting for its grant and non-default multicast GEMs. The implementation remains incomplete for multicast replication, learned-address-dependent bridge operations and legacy ME 78 treatment. Manual/passthrough resource selection still uses the older installer. Physical packet retirement before downstream SID reuse and AES active-bank completion also remain open. The CPU interpreter does not establish hardware VLAN acceleration or standards conformance.

## Optical state and resource ownership

Optical initialization uses validated RTL8290B parameters from the same unit's protected factory partition. The runtime serializes register access and supervises FSU, diagnostics, thermal events and allocations. Faults stop the attempt and require reboot. Polling currently supplies events because a native GPIO interrupt domain is not implemented. Electrical inhibition, timing and optical output still require measurement. [The optical and persistence guide](overlay/tools/tenda-hg1/OPTICS-PERSISTENCE.md) describes the sequence and limits.

The [runtime table correction](reports/optical-runtime-20261113/README.md) keeps two SerDes tables out of discarded initialization memory and makes detected section-lifetime mismatches fatal during compilation. The actual MIPS object and complete image pass the new checks. Full SerDes reinitialization remains disabled, and this candidate has not been booted on the board; the correction does not resolve the GPIO0 activation failure.

The [shared allocation ledger](overlay/tools/tenda-hg1/SHARED-ALLOCATIONS.md) separates GEM flows, T-CONTs and physical queues. Publication requires confirmed resource ownership. Withdrawal invalidates packet decisions before resources move; pending DMA and uncertain hardware completion retain their owners. On this board the eight managed data T-CONTs share 32 physical queues. Sixty software flow slots do not imply sixty available queues.

The [queue-exhaustion correction](reports/service-handoff-20261113/README.md) preserves receiving GEMs when several services compete for the last upstream queue and allows an existing owner to upgrade even when all flow slots are occupied. The predecessor fails the new regression; the corrected resource code passes 2,293 scenarios on native sanitizers and MIPS under QEMU. Its complete candidate image passes local build and packaging checks without a physical deployment.

An [instruction audit of the original I2C read](reports/i2c-read-audit-20261113/README.md) finds no GPIO access within the selected synchronous event-read paths. Interrupts and electrical behavior remain outside that model, so it does not explain the observed GPIO0 transition or change the activation guard.

The [GPIO state and settling observations](reports/gpio-settling-20261114/README.md) show that a later low request succeeds after optical shutdown, while the activation-time readback remains high through 100.7 ms with the upstream gates closed. The new RAM diagnostic also retains the corrected SerDes tables. It preserves the original activation error, saved configuration and boot partition; authenticated HTTPS LuCI remains accessible. These results do not support a short-delay workaround, and the optical failure remains unresolved.

The driver includes corrections for [receive isolation](overlay/tools/tenda-hg1/RX-INGRESS.md), [receive bindings](overlay/tools/tenda-hg1/RX-BINDINGS.md), [DMA lifetime](overlay/tools/tenda-hg1/TX-DMA-LIFETIME.md), [PON queue retirement](overlay/tools/tenda-hg1/PON-RETIREMENT.md), [offload withdrawal](overlay/tools/tenda-hg1/OFFLOAD-RETIREMENT.md) and [GMAC recovery](overlay/tools/tenda-hg1/NIC-RECOVERY.md). Failed reset completion keeps buffers and descriptors owned and prevents reopening. Optional recovery remains disabled by default. These software ownership rules do not prove that every physical pipeline stage has stopped.

[Per-GEM encryption policy](overlay/tools/tenda-hg1/GEM-ENCRYPTION.md) and [checked AES key exchange](overlay/tools/tenda-hg1/AES-KEY-LIFECYCLE.md) are implemented with failure handling. Active-bank completion and physical encrypted traffic are not qualified. The image includes no foreign optical calibration, subscriber credentials, default password, vendor firmware dump or private signing key. It generates its HTTPS certificate and key at first boot.

## Modular updates

The [package sources](packages/) provide `luci-app-hg1`, `tenda-hg1-port-policy` and the optional `ont-mongoose` telemetry service. They extend LuCI and UCI without changing LuCI's source. Application version 6 introduced the GPON menu, neutral labels and an ordered configuration workflow. Hidden aliases preserve earlier bookmarks. Version 7 distinguishes saved, custom and explicitly empty PLOAM passwords and requires `gpon-provision >= 1-r4`. Signed package upgrades were checked on the physical RAM system without changing saved configuration or the root password. The provisioner pins optical calibration to the protected on-board partition; a user storage path cannot substitute another calibration image. Automatic OMCI settings and direction-specific installation state, introduced with application version 4 and network policy version 3, require the matching packet-policy kernel. Kernel and platform changes require a firmware update.

Existing upstream changes are isolated in [four patch groups](patches/), while new board and driver files remain additive. The source manifest identifies every changed file and removal. [The modularity guide](overlay/tools/tenda-hg1/MODULARITY.md) covers signed APK updates, configuration preservation and the 1 MiB writable-storage limit. Matching package feeds must be used; an earlier binary release's package set is not automatically interchangeable with this source revision.

`prepare_upgrade.py` evaluates another upstream branch, tag or commit in an independent checkout. It applies compatible changes, recognizes patches already present upstream and uses three-way integration for changed context, preserving new upstream content. Conflicts and additive-file collisions stop preparation for review. [The upgrade guide](UPGRADING.md) describes the candidate report, the separate build and hardware checks, and adoption of a new pin. [The integration checks](reports/upstream-upgrade-20261113/README.md) reproduce the current baseline and identify the unresolved source conflicts against a newer OpenXpon revision. This tool does not change the working firmware or promise compatibility with arbitrary OpenWrt releases.

## Installation and recovery

The connected test unit's [stock restoration record](overlay/tools/tenda-hg1/STOCK-RESTORATION.md) documents complete backup verification, 37 checked boot-partition block replacements and a successful normal restart with original U-Boot. Both firmware banks were preserved. This restoration did not install the modern image. The separately built `ram_boot.py` diagnostic disables NOR writes and initially starts a minimal console. Its loop-device support also allows a page-padded copy of the production SquashFS to be mounted from RAM and handed to procd with a temporary overlay. This is a qualification artifact, not an installable firmware.

The `hg1-stock-single-v2` layout protects the original bootloader, environments and factory data below `0x76000`. Kernel `k0` occupies `0x076000..0x280000`, SquashFS `r0` occupies `0x280000..0x700000`, and the persistent JFFS2 overlay occupies `0x700000..0x800000`. If persistent storage cannot be mounted and verified writable, the system attempts a checked RAM fallback and reports it in LuCI.

Initial migration uses `hg1-stock-migration.bin` through the original U-Boot console. It requires backups from the actual unit, writes only from `0x76000` and updates the boot environment without replacing the loader binary. It must never be written at offset zero or uploaded through the stock web updater. Use the instructions shipped with the exact image; [the current development instructions](reports/optical-runtime-20261113/stock-uboot-install.txt) and earlier releases have different hashes, lengths and CRCs.

`hg1-sysupgrade.bin` is intended only for an HG1 already using the complete v2 layout. The updater validates the board, all seven partitions and payload hashes, writes rootfs before kernel from RAM, then checks readback. Normal updates preserve the overlay; `-n` resets it after verification. This layout has one firmware slot, so an interrupted update can require console recovery. A Verified Git commit is not a signature enforced by U-Boot.

Earlier candidate binaries remain in the [private releases](https://github.com/SkateWarp/tenda-hg1-openwrt/releases). A later source commit does not change their contents. Each delivery has its own manifest, source archive and detached signatures.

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

## Validation and outstanding work

[The downstream development report](reports/downstream-services.json) identifies the preceding resource-installation milestone, component results, linked kernel routines and image hashes. Its QEMU control, browser, networking and signed package-upgrade runs use that milestone’s rootfs, recorded in its [build manifest](reports/downstream-services-build-manifest.json). The newer [physical userspace report](reports/physical-userspace-20261113/README.md) identifies the RAM system, the application upgrades and the rebuilt image separately; upgrading LuCI does not imply a physical boot of the rebuilt complete image. Native sanitizer and big-endian MIPS tests exercise production parsers, policy evaluation, NIC functions and ownership transitions with modeled hardware and kernel services. Source reconstruction checks the pinned upstream, patches, file contents, modes and removals; it is not an independent binary rebuild.

The exact HG1 kernel does not boot on the available QEMU board models. MIPSsim reaches unmodeled RTL9602C MMIO; Malta conflicts with its load layout. A separate Malta control kernel handles the Lexra TLS instruction and boots the actual HG1 SquashFS with virtual Ethernet and a private JFFS2 image. The control, browser and network laboratories check local software behavior, including PPPoE/NAT and user translation. They do not execute the HG1 GPON hardware or qualify its optics, NOR, switch and L34 engine. Synthetic browser service fixtures are labelled and hashed separately. [The QEMU guide](overlay/tools/tenda-hg1/QEMU.md) records the substitutions.

The first current network run passed 20 checks, then timed out during PPPoE discovery on a translated service. The diagnostic rerun passed all 23 checks without a firmware or deadline change. A final run passed 24 checks after disabling the virtual NIC's hardware VLAN filter to match the HG1 driver's capabilities and explicitly removing an unused VLAN device before that case. The original failure and both reruns remain recorded; its cause has not been conclusively attributed to either harness change.

[The authentication report](reports/authentication-20261113/README.md) records 12 physical form checks, 25 component tests and 37 LuCI checks on the current rootfs in QEMU, followed by an orderly persistence reboot. Signed upgrades through LuCI also retained their package versions and settings after reboot. The report records the limited Huawei MIB initializer inspection. These results do not qualify optical activation.

Each historical report retains its original image hash and test scope. Physical work must now resolve the optical activation failure, establish safe optical behavior and installed persistence, then validate activation, management synchronization and service traffic with the intended OLT. Outstanding implementation work is described in the packet-policy and standards guides rather than treated as passing hardware coverage.

## References

[The reference-port review](overlay/tools/tenda-hg1/REFERENCE-PORTS.md) records OpenXpon, Galachip, PONWRT, Airoha, ODI, NijikaWrt and blogic/omcid, with revisions and the limited scope of saved private Airoha material. The supplied Peter-Pon page is a preview review pending firmware source publication. The D-Link NijikaWrt review covers its vendor-kernel integration and LuCI packages; no D-Link driver or firmware is included. Selected OpenXpon backports include the [OMCI queue-length correction](https://github.com/alphaonex86/openwrt/commit/ac9c72498202ffcf6e1dd4cd7c43bc662ab66a1a) and [firewall startup correction](https://github.com/alphaonex86/openwrt/commit/58c8e1c446e5e291a1465d55a6f5ab0de97e47b7); they do not change the pinned base revision.

[The standards review](overlay/tools/tenda-hg1/STANDARDS-REVIEW.md) identifies the G.984.3/G.988 editions and amendments, G.984.2 optical scope, IEEE OAM/MPCP reference and G.Sup46/TP-247 checklist. EPON remains unimplemented, and the current consolidated IEEE text remains inaccessible. No standards certification or passed TP-247 case is inferred from component tests. Original licensing and attribution remain in the source files. Documentation is maintained in English prose.
