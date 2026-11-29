# OpenWrt userspace from the read-only panel diagnostic

The read-only panel diagnostic can hand PID 1 to the OpenWrt userspace on a page-padded SquashFS held in RAM. An isolated big-endian MIPS guest completed the handoff for all four staged profiles. Each started procd, netifd, rpcd and uHTTPd, served the real LuCI HTTPS login and completed an orderly reboot. Each UCI test write appeared in the RAM upper layer. The read-only SquashFS retained its original contents.

The earlier physical trial established the loop-device and 4 MiB overlay approach on this board. The current firmware also calls `mount_root done` late in startup. The handoff supplies a no-op mount helper in the volatile upper layer so that startup keeps using the prepared RAM overlay. It sets `INITRAMFS=1` for preinit, moves the verified read-only loop to `/rom` and mounts the temporary storage containing the input at `/mnt/ram-input` read-only. This version has been tested on Malta. Repeating the handoff on an actual HG1 remains a separate test. [Earlier physical userspace trial](../physical-userspace-20261113/README.md)

## Profiles and memory

The VM provided 32 MiB of RAM with a 28 MiB kernel command-line limit. The exact physical diagnostic initramfs ran on a substitute Malta kernel, which reported 21,668 KiB of usable memory. Both input disks were read-only. At the console, only the selected SquashFS was copied into RAM. The kernel retained the loop backing after OpenWrt replaced the console.

| RAM profile | MemAvailable after payload copy | MemAvailable with management running |
| --- | ---: | ---: |
| `ethernet-base` | 11,372 KiB | 4,508 KiB |
| `full` | 10,928 KiB | 3,740 KiB |
| `policy24-ethernet-base` | 11,280 KiB | 4,872 KiB |
| `policy24-full` | 10,936 KiB | 3,788 KiB |

These are point samples in the guest. Peak allocation during boot and the physical HG1 memory margin still need measurement. The full images and Ethernet bases contain the same userspace packages as their corresponding signed releases. This management trial skips the optical startup units, removes automatic module lists in the volatile upper and locks further module insertion until reboot. Physical optical activation and forwarding performance are outside the measured result.

## Kernel modules

All 67 stripped module files matched byte-for-byte between the production panel build and the actual read-only target build. This includes the independently rebuilt external GPIO module. All undefined module symbols resolved against the diagnostic build’s export table. The two kernel configurations have different feature sets, and the diagnostic has no production APK kernel-ABI assignment. The handoff uses built-in drivers for management. The separately supplied optical module remains available for a distinct diagnostic experiment after a fresh boot.

## Running the handoff

The prerequisite is the signed read-only HG1 diagnostic bundle containing the four page-padded payloads. The host preparation tool verifies the bundle against the established signing key, validates the uImage and reads the helper digests from its embedded initramfs. It generates the exact script used in the four guest runs.

```sh
python3 tools/ram_handoff/prepare.py /path/to/signed-diagnostic /path/to/handoff.sh
```

The tested output SHA-256 is `dfa877427120531b08d2f935150494197c8e97d572e5f3a07b6cb153ff38d7e4`. After the verified physical diagnostic has booted to its initial serial shell, stage the handoff script and one payload in that shell's `/tmp`. Keep the payload's filename. For the policy 24 Ethernet base, PID 1 runs the following command.

```sh
exec /bin/busybox sh /tmp/handoff.sh policy24-ethernet-base
```

A changed payload returned the initial shell with module loading and mounts still in their original state. An occupied temporary mountpoint also returned the shell. After clearing that test obstruction, the same guest reused a correctly inspected loop and completed the handoff. The console checks writable MTD flags before it commits and runs the remaining optical and module restrictions only in RAM. After a successful handoff, rebooting discards the temporary settings.

The field device, shared Internet connection, U-Boot and NOR were untouched during qualification.
