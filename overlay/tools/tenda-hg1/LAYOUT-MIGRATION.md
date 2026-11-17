# Moving from the v2 single slot to the larger overlay

The v3 layout extends `rootfs_data` by 640 KiB into the end of the old root partition. The original U-Boot still reads the kernel at `0x076000` and the root filesystem remains MTD 5 at `0x280000`. The writable overlay now begins at `0x660000`. The firmware transfer begins at `0x076000`, above the loader, redundant environment and factory calibration. The v2 and v3 sysupgrade handlers each require their own installed geometry.

Keep a verified complete flash backup and a separate OpenWrt configuration backup from the unit being migrated. Save the optional package requests separately if they should be reinstalled. The existing v2 system can produce the configuration archive with System → Backup / Flash Firmware or `sysupgrade -b`. The following command reads the optional package requests from the running system.

```sh
awk 'FILENAME == ARGV[1] { base[$0]; next } NF && !($0 in base)' \
    /rom/etc/apk/world /etc/apk/world
```

On the Linux build computer, verify the candidate's signatures and checksums. Use BusyBox and OpenWrt's host `mkfs.jffs2` to prepare a private migration payload. The HG1 needs 4 KiB eraseblock support and the tool checks the cleanmarkers before writing the output. Supply the complete verified v3 build directory with its build manifest, kernel, rootfs and device tree.

```sh
python3 tools/tenda-hg1/prepare_migration.py \
    --candidate /path/to/verified-v3-build \
    --backup /path/to/private/hg1-config.tgz \
    --world /path/to/private/optional-world \
    --mkfs staging_dir/host/bin/mkfs.jffs2 \
    --output /path/to/private/hg1-v3-preserve-config.bin
```

The private payload uses the same original-U-Boot transfer address, write range and length as the clean v3 migration file. Use the SHA-256 and CRC32 printed for the private file to verify transfer and readback. The v2 installation already has the correct kernel boot command and root argument. Existing v2 units can keep their saved environment. The console recovery procedure in the candidate's installation notes applies to the payload region. Keep a verified copy of the original unit's image available throughout the operation.

The prepared volume contains the existing upgrade journal with the saved backup and the expected kernel and rootfs hashes. The first v3 boot verifies both payloads before restoring the settings, including the saved optical startup preference. It marks the restored overlay ready before handing it to fstools. The new image supplies its own package database. Use the matching signed feed to reinstall requested software from the list saved at `/etc/backup/apk-world.before-upgrade`. Keep the backup and the assembled migration file private because they contain the saved configuration.
