# HG1 kernel and image review — 2026-10-17

This historical review concerns the original read-only A/B qualification profile. Its bank limits, eight-partition layout, disabled NOR writer and RAM-only overlay are not the current image contract. [Optics and persistence](OPTICS-PERSISTENCE.md) describes the current seven-partition layout, protected NOR writes and JFFS2 storage. The historical measurements below are retained to explain the configuration decisions.

Offline source/configuration review of fork commit
`0cd8ab72338e60e9c6a61f9f85bb90e646204036` plus the HG1 changes.
This is not a boot result or proof that the image fits. The final kernel
`.config`, uImage, SquashFS and size-verifier result remain authoritative.

The banks allow a complete legacy uImage of **1,310,720 bytes** and a SquashFS
payload of **2,637,824 bytes**. The last 4096 bytes of each rootfs partition
belong to ZRV1. The DT exposes 30,712 KiB of the 32 MiB RAM; its two PBO
reservations consume the remaining 2056 KiB before kernel/userspace costs.

## Required contracts

The historical cpu and boot contract was as follows. `REALTEK_LUNA`, big-endian MIPS32 R1, the platform's R3K TLB/R4K cache selections, `MIPS_RAW_APPENDED_DTB`, `MIPS_CMDLINE_DTB_EXTEND`, OF and reserved-memory support. Preserve RLX compiler erratum flags.

The historical flash root contract was as follows. `MTD`, `MTD_OF_PARTS`, `MTD_ROM`, `MTD_PHYSMAP`, `MTD_PHYSMAP_OF`, `MTD_BLOCK`, `BLOCK`, `SQUASHFS`, `SQUASHFS_XZ`. Keep `MTD_CMDLINE_PARTS=n` and `MTD_PARTITIONED_MASTER=n`.

The historical a/b mapping contract was as follows. Exactly eight DT partitions: r0 remains mtd5, r1 remains mtd7. ZRVBoot already supplies `root=31:5` / `root=31:7`. Do not add a hardcoded root, `linux,rootfs`, a partition named `rootfs`, or an extra MTD before these banks.

The historical writable runtime contract was as follows. `TMPFS`, `OVERLAY_FS`, the normal tmpfs/xattr support and `/lib/preinit/79_hg1_ram_overlay`. This overlay is volatile. No persistent configuration storage is provided.

The historical ethernet contract was as follows. `RTL9602C_ETH=y`, `LUNA_GPON=y`, `LUNA_ETH_MIB` and selected `GPON_CORE`. The NIC directly calls GPON PBO initialization; disabling the GPON node/driver breaks that shared infrastructure. Keep CRC32, the SoC timer/interrupt/clock/DMA support, Ethernet/INET/UNIX sockets, bridge and VLAN support.

The historical mongoose/uci contract was as follows. ELF/script execution, procfs, sysfs, tmpfs, networking, signals, timers/event APIs and the procd/netifd/ubus/UCI dependencies. Procd mounts tmpfs on `/dev` and creates devices from sysfs; the OpenWrt default `DEVTMPFS=n` is valid. Mongoose is userspace; it does not need the vendor Realtek libraries, wireless, containers or eBPF syscall/JIT.

The historical first boot contract was as follows. Serial console/early console for diagnosis. Optical transmission remains prohibited by DT `realtek,laser-off` plus hold/skip-BOSA boot parameters. WAN auto-start is disabled.

## Configuration traps and size candidates

OpenWrt merges generic + target + `env/kernel-config`, then appends
top-level `CONFIG_KERNEL_*` values and package kernel selections. Inspect
the resulting kernel `.config` after Kconfig normalization, not only the
two fragments. Residual child symbols under disabled parents disappear
only during normalization.

The first effective Linux 6.18.31 configuration explains why
`DEBUG_KERNEL=y` survives a direct `n`: `init/Kconfig:1642` defines
`EXPERT`, which selects `DEBUG_KERNEL` at line 1645. Keep `EXPERT` to
retain control over optional standard features. `DEBUG_KERNEL=y` alone
does not establish that unwanted debug facilities remain enabled; check
those facilities individually. The first merged `.config.set` correctly
contained `DEBUG_KERNEL=n` and `DEBUG_INFO=n`, so this was Kconfig
selection rather than a lost fragment.

The inherited `DEBUG_INFO_DWARF_TOOLCHAIN_DEFAULT=y` selects hidden
`DEBUG_INFO` again (`lib/Kconfig.debug:259-262`). Select the visible
`DEBUG_INFO_NONE=y` choice and explicitly clear
`DEBUG_INFO_DWARF_TOOLCHAIN_DEFAULT`, `DEBUG_INFO_DWARF4` and
`DEBUG_INFO_DWARF5`. Turning debug information off mainly reduces
build/debug artifacts; it does not alone prove a smaller stripped
uImage. Likewise, `SOFTLOCKUP_DETECTOR=y` selects `LOCKUP_DETECTOR`, so
disable the former and its `BOOTPARAM_SOFTLOCKUP_PANIC` option rather
than only trying to clear the hidden latter symbol.

`CONFIG_KERNEL_EXTRA_FIRMWARE=""` is necessary even after disabling WLAN;
the target default otherwise embeds radio firmware and regulatory files.

`base-files` selects `procd-seccomp` while `USE_SECCOMP=y`. Merely setting
`PACKAGE_procd-seccomp=n` is overridden. The HG1 top-level fragment now
disables `USE_SECCOMP`; the final configuration must confirm the result.

`TARGET_SQUASHFS_BLOCK_READERS` and `SMALL_READERS` control host mksquashfs
threads, not the ONT decompressor. For a single kernel decompressor select
the visible choice `SQUASHFS_COMPILE_DECOMP_SINGLE=y` and disable
`SQUASHFS_COMPILE_DECOMP_MULTI_PERCPU`; setting only hidden
`SQUASHFS_DECOMP_SINGLE` is overridden by that choice. Keep the fragment
cache at 1. A 256 KiB filesystem block balances compression and runtime
memory; its fit still needs measurement.

The first effective kernel configuration already excludes `MTD_CFI`,
its command-set drivers, `MTD_LUNA_NOR`, `MTD_ONU_CRASHLOG` and
`MTD_PHRAM`. `MTD_PHYSMAP` accepts `MTD_ROM` without CFI, so the HG1 ROM
root contract is retained. Further candidates include unused disk
partition parsers, GPON diagnostic categories and
`RTL9602C_FLOWOFFLOAD`; those remain choices to verify against measured
footprint and the intended functionality.

IPv6 multicast and segment-routing fragments have a later override:
the top-level `KERNEL_IPV6_MROUTE=y` and `KERNEL_IPV6_SEG6_LWTUNNEL=y`
are appended after the kernel fragment. Clear these two top-level
symbols as well. This preserves ordinary IPv6 addressing and routing.

`GPON_CORE` and `LUNA_ETH_MIB` are selected dependencies and cannot be
removed while retaining their drivers. `HAVE_PCI=y` may remain selected
by the platform even with `PCI=n`; that alone does not enable PCI code.
Classic `BPF=y` may remain for socket filtering even with syscall/JIT off.

The current router package set includes firewall4/nftables, PPPoE and
IPv6. Packages select netfilter/PPP modules after the kernel fragment;
their flash cost moves into SquashFS. Disabling these silently would
reduce the intended router functionality. Treat any smaller LAN-only
configuration as a separately labelled experiment.

`SLUB_TINY`, log-buffer reduction, the 256-entry NIC RX ring and disabled
cgroups/namespaces address RAM. Kernel plus application working set and
concurrent requests still require runtime measurements. Do not infer RAM
sufficiency from the compressed flash sizes.

## Compiled variant 3 and next size experiment

The third build produced a complete unsigned uImage of **1,381,877 bytes**,
**71,157 bytes over** the existing kernel bank. Its SquashFS was
**2,447,600 bytes**, within the separate rootfs payload limit. Moving IPv6
and the Linux bridge to modules therefore helped the kernel but did not yet
make that build fit. Installed-module dependency closure is checked by
`inspect_rootfs.py`; the board checker only checks their kernel configuration.

The effective variant-3 configuration confirms `DEBUG_INFO_NONE=y`, the
single SquashFS decompressor, IPv6/bridge modules, and disabled IPv6 multicast
routing/segment routing. CFI, Luna NOR writes, crashlog and phram remain
excluded. `DEBUG_KERNEL=y` remains the expected `EXPERT` selection described
above. The partition source and DT never introduce a `rootfs` or `firmware`
partition: generic MTD split support can remain compiled without triggering
on `r0`/`r1`. In this kernel, `mtd_partition_split()` acts on a `rootfs` label,
`linux,rootfs` property or the configured firmware label; none is present.
OF subpartition parsing finds no child table in any of the eight partitions.
`CMDLINE_BOOL=n` also prevents a built-in command line overriding the bank
selection. MIPS command-line extension appends the bootloader's arguments to
the DT arguments; the DT does not supply a competing `root=` value. The flash
node inherits a 64 KiB `erase-size` property from the SoC description, which
is not a claim that HG1 erase geometry has been qualified: this ROM-only
profile has no program/erase path or writable overlay using that value.
The MSDOS/EFI/OF **block-device** partition parsers in variant 3 are separate
from fixed MTD parsing; they do not insert extra MTD indices. They are still
unneeded footprint for this fixed ROM-root profile and can be disabled.

`HG1_SMALL_KERNEL` is a new, explicitly selected, default-off experiment.
It depends on `REALTEK_LUNA && CPU_MIPS32_R1`. When enabled by the HG1 fragment,
the Realtek Ethernet/GPON objects and shared GPON protocol directory omit
their local `-O2` overrides and retain the kernel's global `-Os`. Other
profiles retain `-O2`. No protocol function or erratum option is removed.
Variant-3 object text sizes before this change were 123,905 bytes for
`luna_gpon.o`, 51,674 for `rtl9602c_eth.o` and 9,364 for `luna_ponmac.o`;
shared GPON also forced `-O2`. Those sizes are uncompressed object text,
not predicted image savings. Throughput and latency under `-Os` remain
unqualified until hardware tests are separately authorized.

The target's `-mfix-rlx` and `-fno-schedule-insns2` remain untouched. A query
of the actual GCC 14.3 compiler with those flags and `-Os` confirms
`-fschedule-insns2` remains disabled. The next compilation must also confirm
that its `.o.cmd` files have no later `-O2` override. Disabling unused initrd,
core dumps, RFKILL, LWTUNNEL, disk partition parsers and hardware flow offload
is a separate fragment change; the profile already turns flow offload off
in UCI. These experiments do not establish fit until the resulting uImage
and SquashFS are measured again.

The fourth build measured **1,343,537 bytes** for uImage, still **32,817
bytes over** the bank; SquashFS was **2,446,760 bytes**. Its next experiment
adds `LUNA_PROC_DIAG=n`, which omits only the registered dump readers for
`/proc/gpon`, `bosadump`, `pidump`, `swdump`, `oltcap` and `ploamcap`.
The new option defaults to `y` and depends on `LUNA_GPON`, preserving existing
profiles. Registration and removal use `if (IS_ENABLED(...))` so the compiler
still sees valid references while removing unreachable display code and
strings. The protocol implementation, activation, controls, cached
`/proc/gpon_health`, `gpon_log`, `gpon_timing` and monitor are retained.
The HG1 provisioner and Mongoose read cached health; neither needs the full
dump. The inherited LuCI rpcd plugin was its remaining HG1 base-files consumer,
so the HG1 policy now removes `usr/libexec/rpcd/gpon`. The optional `onu-diag`
package is not selected. Do not enable a tool requiring the full dump while
this option is off.

Before that change, the five directly affected handlers in the variant-4
object occupied 12,060 bytes of text, excluding diagnostic-only helper code
and strings. This is not a forecast of compressed savings. The build must
confirm absence of those symbols and retention of `luna_health_show`, then
remeasure the complete uImage. The next configuration also moves AF_PACKET
to an early-loaded module and uses classic LRU instead of `LRU_GEN`;
`COMPACTION` and `MIGRATION` remain enabled for the constrained RAM. The
normal LZMA recipe is retained. These combined changes still require runtime
qualification rather than assuming unchanged throughput or memory behavior.

## Repeatable compiled-DT and kernel check

After a build, run:

```sh
python3 tools/tenda-hg1/check_board_kernel.py \
  --output tools/tenda-hg1/reports/board-kernel-check.json
```

Use `--dtb` and `--kernel-config` to inspect an archived pair. The report
contains SHA-256 input hashes and 20 checks: exact eight-bank order and
read-only flags, one 8 MiB ROM flash, no rootfs/split/subpartition trigger,
the two RAM spans and PBO reservations, bootloader root preservation, optical
gates and wiring, required built-in root/Ethernet features, excluded flash
writers and five mocked preinit dispatch cases. This checker never executes
target binaries or mounts a filesystem. It does not establish hardware boot,
runtime RAM margin, image fit or acceptance of a vendor signature.

The initial report used the DT extracted from the appended end of the
variant-3 uImage and its archived effective configuration, passing 20/20.
Negative checks rejected an added root argument, writable partition, ninth
partition, rootfs auto-probe property, enabled NOR writer, missing ROM driver,
missing optical DT gate and truncated DTB. A report for a later build must
be regenerated from that build's actual DT/config pair.

## Output preservation and first-boot hygiene

`Build/check-size` in this tree removes an oversized image but ends with the
successful `rm`; make success alone is not the fit gate. The HG1-only
`hg1-audit-copy` stage saves `KDIR/hg1-audit/unsigned-kernel.bin` before the
automatic kernel guard and `unsigned-rootfs.bin` before the rootfs guard.
The existing limits remain unchanged. If the kernel is oversized, OpenWrt
refuses the dependent image recipe before its rootfs copy stage; collect
the generated `KDIR/root.squashfs*` for the offline rootfs report instead.
These diagnostic files are unsigned components, never an install package.

The HG1-only `tenda-hg1-port-policy` package removes the fork author's SSH
authorized key and inherited telnet, automatic serial shell, WAN reboot
recovery, crashlog startup, WiFi and HTTP-only defaults **before SquashFS
creation**, and removes the full-dump rpcd plugin unused by Mongoose.
`prepare_rootfs` runs this postinst before enabling init
services. The original files for other profiles remain untouched. Its UCI
defaults select `br-lan`/eth0 at 192.168.1.1/24, keep WAN disabled, disable
hardware/software flow offload and request normal console login. No account
password or authorized key is embedded by this package.

Checks completed: DT compiled and inspected for contiguous 8 MiB mapping,
read-only flags and bank indices; shell syntax checks; five mocked preinit
dispatch cases; offline policy fixture with 15 removed paths and three
removed service links, idempotence, no-op outside image construction and
explicit refusal of `/` as the image root. No make was run by this review,
and no device was contacted.
