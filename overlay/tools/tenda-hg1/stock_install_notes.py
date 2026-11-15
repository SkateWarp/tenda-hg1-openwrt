#!/usr/bin/env python3
"""Generate reviewable stock-U-Boot instructions; never contact a device."""
from pathlib import Path
import json
from check_package import inspect,OUT
r=inspect()
if r['status']!='PASS':raise SystemExit('Package validation failed')
crc=r['factory_crc32'];size=r['artifacts']['hg1-stock-migration.bin']['bytes']
text=f'''Tenda HG1: candidate migration with the ORIGINAL U-Boot

This procedure has not been executed on an HG1. Confirm the board, the console
and backups from the actual unit before installation. Do not use the Tenda web
updater or write this file at offset zero. The payload covers only
0x76000..0x800000 and contains {size} bytes (0x{size:x}). Its CRC32 is {crc}.
SHA256: {r['artifacts']['hg1-stock-migration.bin']['sha256']}

The captured reference B1 is U-Boot 2011.12.NA-svn198 (May 28 2021). Its archived
mtd0 SHA256 is 8c8aacb9c49a4e98cfbc2ec587455743611ee3ee561d9780b0eda0653aea4e85.
A different revision requires reviewing its command behavior and memory layout
before using these addresses.

Keep a complete 8 MiB dump, separate boot/env/env2/config backups and printenv
output outside the ONT. They must belong to this unit. Maintain a working serial
console and uninterrupted power. Serve hg1-stock-migration.bin by TFTP on an
isolated local Ethernet network, interrupt U-Boot and set ipaddr/serverip for
that network. Enter one command at a time. Check that the serial console echoes
the full command exactly before pressing Enter.

Load the image and check length and CRC before erasing anything:

   sf probe 0
   tftpboot 80800000 hg1-stock-migration.bin
   printenv filesize
   crc32 80800000 {size:x}

The hexadecimal filesize must be {size:x} and the CRC must be {crc}. Stop if
either differs, and verify SHA256 on the computer as well. Only after those
checks succeed, run each of these commands separately and confirm its success:

   sf erase 76000 {size:x}
   sf write 80800000 76000 {size:x}
   sf read 80800000 76000 {size:x}
   crc32 80800000 {size:x}

Readback must return exactly {crc}. If it fails, do not change the environment
or reboot: reload and verify the payload and recover through the console.
Boot, environments and factory config are outside the payload range, but both
old firmware images are replaced by one image slot.

After successful readback, change only the boot policy while retaining the
original bootloader binary. Do not invoke the stock b0/b1 or upimgtar scripts:

   setenv boot_slave 0
   setenv verify y
   setenv bootargs 'console=ttyS0,115200 root=31:5 rootfstype=squashfs ro'
   setenv bootcmd 'sf probe 0 && sf read 80800000 76000 20a000 && bootm 80800000'
   printenv bootcmd bootargs boot_slave verify

Check all four values against the commands above before saving. Re-enter any
value that differs and read it back again. Once the values match, run this
command separately:

   saveenv

saveenv updates the redundant environment through the original U-Boot. Linux
keeps both environment sectors read-only. A Verified Git signature does not
provide a firmware signature understood by this bootloader.

Keep the console open and try the configured boot command:

   run bootcmd

Check Linux startup, all seven partitions, LAN 192.168.1.1 and a writable JFFS2
/overlay. Set a root password with passwd before using the web interface.
Optical channels and /proc/gpon_health must report actual state. Configure the
service's PPPoE/DHCP and VLAN settings without importing another unit's identity
or calibration.

Save a configuration change, reboot and verify that it survives. Then qualify
O5, OMCI, routing/NAT, passthrough and acceleration under controlled conditions.
The interface reports a failed persistent mount; a temporary RAM overlay is
not evidence of stable persistent storage.

For later updates on the v2 layout, validate the package before applying it:

   sysupgrade -T /tmp/hg1-sysupgrade.bin
   sysupgrade /tmp/hg1-sysupgrade.bin

Normal updates preserve the entire overlay. The -n option resets it only after
both payloads have been verified. Never use -F to bypass board/layout checks.
Power loss during a single-slot update can require U-Boot console recovery.
'''
(OUT/'STOCK-UBOOT-INSTALL.txt').write_text(text)
print('Generated reviewed-address installation notes; no device accessed.')
