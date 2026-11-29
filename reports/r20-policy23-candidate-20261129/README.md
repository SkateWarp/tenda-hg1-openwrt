# HG1 optical driver r20 and gateway policy r23

This candidate uses the OpenXpon snapshot at `17e9e8348e529798e09430a290796ec37ebb1290` and Linux 6.18.63. The full image includes the optical driver, OMCI, LuCI, routed and half-bridge PPPoE, and IPTV r13. The Ethernet-base image starts with Ethernet and LuCI. Its owner can install the optical and service packages from the matching feed later. Both profiles use the same unchanged board kernel.

| Profile | Installed packages | SquashFS bytes | Space left in root partition | Sysupgrade SHA-256 |
| --- | ---: | ---: | ---: | --- |
| Full | 124 | 4,030,594 | 32,638 bytes | `57cce3f5d85bff4df023844181c8d68e0da4e5c73351a19154a230c4a0855ab6` |
| Ethernet-base | 115 | 3,701,536 | 361,696 bytes | `d5e7ed5942bfc6c8442008a64238c1d12a9ff453dbb9e12f6ad49861513b115c` |

## Changes since r19

Optical driver r20 changes how the driver retires queues during an administrative restart. The driver still inhibits the optical path during recovery. A warm restart of the previous module timed out while draining a queue on the physical HG1. The exact r20 module passed its offline regression suite and has the same 170 kernel imports as r19. A warm restart with r20 on the physical board is pending.

Gateway policy r22 replaced a fractional sleep that BusyBox rejected in both shipped profiles. It now checks DHCP readiness immediately and retries at one-second intervals for up to three seconds. The r23 helper also handles a LAN client starting with an empty IPv4 neighbor table. When both LAN and global reverse-path checking are disabled, the helper temporarily enables loose checking on the handoff LAN. Cleanup tracks the interface and restores its previous setting. This addresses a source-validation failure reproduced on Linux with an empty neighbor cache. A previous physical Windows handoff received the public lease and both routes, then left the gateway neighbor unresolved. That trial used r19 in RAM on the installed r16 system. Correlation of the two failures and a successful physical Windows half-bridge trial both remain open. [Windows field report](https://github.com/SkateWarp/tenda-hg1-openwrt/blob/8e3cd6141d7741c050a3d5f5fbbaa71a6133f884/reports/optical-live-o3-pll-20261129/vlan100-half-bridge.md)

IPTV r13 is identical to the package shipped with r19. The matching repository contains 127 signed APKs. Relative to r19, only the versions of the optical driver and the port policy changed. The full image replaces the driver ELF and the half-bridge helper and updates the two APK database files. In the Ethernet-base image only the helper and its package records changed.

## Packaging and recovery

A verified signature on an early local package did not reveal a trailing newline in its description. Installing it on a fresh root returned success. Reopening the package database then failed on both profiles. The replacement preserves the predecessor’s exact description. Each profile installed the replacement from the offline feed and opened its installed inventory in a new APK process. The portable composer now obtains the installed package list through that same native query. The signed APK included here is `26ce14e60b9d0648548c6f7394a18ef4a04fa74c1f275f14376e12cf40122a31`.

Clean reconstruction verified all 436 source files, four patches and twelve removals against the pinned upstream. Independent builds reproduced both SquashFS files, both complete sysupgrade archives and the full stock-migration payload byte for byte. The installation check compared both filesystems with the signed r19 controls, including file contents and ownership, device numbers, link targets and modes. The matching feed resolved the optional optical, IPTV and SIP packages offline.

Both sysupgrade archives target the existing `hg1-stock-single-v3` layout. The separate full migration payload covers `0x076000` through `0x7fffff` inclusive and initializes the 1,664 KiB writable user volume. The bootloader, both environment sectors and the factory configuration lie below this range. The synthetic flash tests used the upgrade scripts from each new image and checked both preservation and clean-upgrade paths. The candidate contains factory defaults.

## MIPS boots and factory reset

The actual SquashFS from each image booted twice with a substitute MIPS Malta kernel, 32 MiB of RAM and a 1,664 KiB writable JFFS2 volume. LuCI served its HTTPS login form on all four boots. Factory reset restored the changed voice setting while keeping all 124 packages in the full image. In the Ethernet-base guest, a signed PPPoE Discovery package installed into the writable volume survived reset and the inventory grew from 115 packages to 116. These emulator runs exercise userspace, the package manager and reset handling. Optical registration, the physical switch and the flash boot path require the HG1.

In a separate cold MIPS guest, the final signed r23 package answered three out of three gateway ARP requests and left all three address-conflict probes for the offered address unanswered. The client reached the gateway and a peer across tagged PPPoE, then renewed to a new address and new DNS servers after a redial. WAN teardown restored the previous source-validation setting. The r21 MIPS control also resolved the gateway with an empty client cache, so this MIPS result cannot establish the cause of the physical Windows failure.

Windows 11 PE 24H2 build 26100.1742 also tested the final signed r23 package against the MIPS guest over an emulated e1000 adapter. Windows renewed the /32 lease and installed both the on-link gateway route and the default route. With its neighbor cache cleared, it resolved the gateway and received all three source-bound echo replies from both the gateway and the isolated PPPoE peer. Windows curl received HTTP 200 and a certificate-validated HTTPS 200. The 1,048,576-byte HTTPS response matched the server's SHA-256 checksum.

Both complete images still need a physical boot. The outstanding field checks include Windows cold handoff with the actual Ethernet adapter, r20 optical service restart, PON hardware NAT and end-to-end ISP throughput.

## Reproducing the qualification

Use the signed base, the extracted matching feed and the host programs from the pinned OpenWrt build. Run the filesystem composer as root in an isolated Linux environment so extraction preserves ownership and device nodes.

```sh
python3 tools/reproduce_candidate_rootfs.py \
  --candidate "$candidate" --base "$signed_base" --feed "$feed/packages" \
  --apk "$openwrt_host/bin/apk" --mksquashfs "$openwrt_host/bin/mksquashfs4" \
  --profile full --output ./full.squashfs
```

Select `ethernet-base` for the smaller image. The boot test writes its records to the candidate directory. Use a working copy of the signed bundle to repeat the test.

```sh
python3 tools/qualify_candidate_boot.py \
  --candidate "$candidate_copy" --malta-kernel "$malta_kernel" \
  --extra-apk "$feed/packages/pppoe-discovery-2.5.2-r3.apk"
```
