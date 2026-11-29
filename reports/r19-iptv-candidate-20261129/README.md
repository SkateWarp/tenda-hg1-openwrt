# HG1 optical r19 and IPTV r13

This candidate uses OpenXpon snapshot `17e9e8348e529798e09430a290796ec37ebb1290`, Linux 6.18.63, gateway policy r21, optical driver r19 and IPTV r13. All 127 APK signatures and the repository index were checked against the same public key as the preceding release. The previous full and Ethernet images remain independent controls.

| Profile | Installed packages | SquashFS bytes | Free in root partition | Sysupgrade SHA-256 |
| --- | ---: | ---: | ---: | --- |
| Full | 124 | 4,030,598 | 32,634 | `ff7c811d4535413fa366a0010a8c768502f07c5f24e4fee70e2f2c336dc8f446` |
| Ethernet | 115 | 3,701,932 | 361,300 | `56aa07d4abcc848d04214f1925b6db0c8351a515a2957365e191bcff3c8295e5` |

Two fresh full builds and the independent rootfs tool produced identical SquashFS bytes. All paths in both images were compared with the preceding signed images, including regular file contents, mode, owner, device nodes and symlink targets. Five paths changed in the full profile. They contain the GPON module, the two IPTV runtime files and two APK database files. The Ethernet root filesystem stayed byte-identical. The upgrade fixture exercised the scripts extracted from each image and preserved the factory area, both environment sectors and the bootloader.

In QEMU, the actual HG1 SquashFS boots with a substitute MIPS Malta kernel, 32 MiB of virtual RAM and a 1,664 KiB writable volume. The qualification opens the LuCI login before and after factory reset. It checks the full optical module checksum and both package versions. It also verifies that a separately installed PPPoE Discovery APK survives the reset in the smaller profile.

On the physical HG1, this exact module loaded in RAM reached O5 twice at OMCC 0x86 and established two VLAN 100 PPPoE sessions. An ordinary optical service stop and restart timed out while draining queue 32. A full Linux reboot and reload of the same module restored O5 and PPPoE. A wired Windows client then received HTTP 200 over HTTPS. The combined NOR image has yet to boot on the HG1. [Physical r19 qualification record](https://github.com/SkateWarp/tenda-hg1-openwrt/blob/3e3909c951e40c3c2c090d25046f3b6e3100aa46/reports/optical-live-o3-pll-20261129/r19-warm-restart.md)

## Reproducing the images

Verify the candidate's detached manifest with the existing release certificate and check every file before extracting the feed. The rootfs tool takes the preceding signed base build, the extracted matching APK feed and the host programs from the OpenWrt build. Run the composer as root in an isolated Linux build environment to preserve file ownership and device nodes.

```sh
python3 tools/reproduce_candidate_rootfs.py \
  --candidate "$candidate" --base "$signed_base" --feed "$feed/packages" \
  --apk "$openwrt_host/bin/apk" --mksquashfs "$openwrt_host/bin/mksquashfs4" \
  --profile full --output ./full.squashfs
```

Select `--profile ethernet-base` to reproduce the smaller image. The guest test takes the Malta control kernel and the extra signed package from the feed.

```sh
python3 tools/qualify_candidate_boot.py \
  --candidate "$candidate" --malta-kernel "$malta_kernel" \
  --extra-apk "$feed/packages/pppoe-discovery-2.5.2-r3.apk"
```

To retain the original signed directory, run the guest test against a working copy. The guest test writes its observations to `qualification/` in that copy. The release archive also contains the complete source and package version inventory and the hashes of the preceding manifests.
