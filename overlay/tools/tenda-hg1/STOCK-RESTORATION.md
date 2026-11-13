# Original U-Boot restoration on the test HG1

On 13 November 2026, the connected HG1 was restored from ZRVBoot 1.3.1 to
its original U-Boot. An independent readback matched the original image,
and a subsequent normal restart reached the existing Linux firmware with
Ethernet, HTTP and SSH available. This establishes the restoration and
normal boot of the original loader. It does not establish a modern OpenWrt
boot or optical interoperability.

The restored 256 KiB boot partition has SHA-256
`8c8aacb9c49a4e98cfbc2ec587455743611ee3ee561d9780b0eda0653aea4e85`.
The observed banner is `U-Boot 2011.12.NA-svn198 (May 28 2021 - 17:01:35)`.
The removed image had SHA-256
`3a222e5265900c013c2176bbc62bf20a7205e744de7050c9358d8d816c0ff902`.
These hashes describe the exact transition performed; they are not a
general recipe for another installed loader or a different board.

## Backups and identity

The unit was identified through its Ethernet identity, serial console,
existing SSH host key and its own archived migration record. Each of the
eight nonoverlapping MTD partitions was read twice before restoration.
The reads matched and covered all 8 MiB of flash. A second local backup
copy was verified before changing the device. Alias partitions were not
concatenated into the full backup.

The original boot image came from this unit's archived pre-installation
capture. Bootloader equality with a different unit would not establish
identity or authorize copying its configuration. Full backups, environment
contents, subscriber configuration, calibration and raw console captures
remain private local evidence and are not included in this repository.

## Executed restoration

The restoration program admits only the pinned original and installed
images, validates NOR geometry and compares the current device against its
backup. It writes the changed payload blocks before the shared header
block, verifies that region, and then clears changed tail blocks. The
physical run reported 37 planned blocks, 37 erase attempts and 37 verified
blocks. Every affected block was 4 KiB. The shared block at `0x16000`
also contains the last 80 bytes of the unchanged preloader: the procedure
is not atomic across power loss.

An earlier statically linked musl build crashed during its read-only dry
run. No write window had been opened, and an independent boot-partition
read confirmed unchanged bytes. The cause of that crash was not isolated.
The same production C sources were rebuilt dynamically against the
vendor-compatible uClibc environment with MIPS-I code generation. That
binary passed the on-device dry run and seven simulated NOR transactions
in RAM before the real operation. Seven native ASan/UBSan tests also
covered the adapter, write ordering and fault handling.

The executed dynamic binary was 16,356 bytes, SHA-256
`7d5bb5726e73f1291b2854c321549666b34380d527b54ae70be6ce2b8aa7953b`.
It used Bootlin GCC 10.3 with `-march=mips1 -mabi=32 -mfp32 -no-pie`,
ordinary dynamic uClibc and `-shared-libgcc`. A static instruction scan
found no forbidden candidates; that scan alone was not treated as proof
of execution compatibility. The dry run, simulated transactions and real
operation supplied the separate physical execution evidence.

A temporary module opened the vendor kernel's boot-partition write flag
only for the checked operation. Its name does not imply a one-write limit
or timeout: the complete boot partition remains writable while it is
loaded. The operation ran independently of the SSH connection and unloaded
the module afterward. No automatic reboot or speculative rollback followed
the writes. Independent reads then verified the complete restored boot
image twice and byte equality of both environments, configuration and both
firmware banks against the fresh backup.

## Restart and protection scope

After successful readback, a separate normal restart was captured through
COM8 at 115200 baud. The original preloader decompressed stock U-Boot;
U-Boot verified and started the existing bank B kernel. HTTP and SSH
returned, and the boot-partition hash still matched the original image.
The environments remained byte-identical. The vendor firmware changed
bytes in its writable configuration partition during boot, so the
pre-reboot equality result is not claimed for that later configuration
capture.

Before restart, unloading the temporary module restored MTD flags to
`0x800`. Stock boot arguments contain `256K(boot)` without `ro`; therefore
the vendor kernel exposed `0xc00` after its normal restart. The temporary
module was absent. The environment was not rewritten to disguise this
stock behavior. The modern HG1 device tree independently marks the boot,
environment and factory regions read-only, and the first RAM diagnostic
kernel is compiled without NOR write support at all.

## Prior recovery incident

The earlier brick reported in the ONT chat involved another unit and the
preloader's hidden `xmodem` flash-update path. The recorded handler reached
an erase request before starting its receiver, while code still resided
in NOR. The observed warning was `NOR Driver should be in SRAM!`; the
exact final flash contents were not recovered. This is not evidence that
all flash was erased.

That preloader command is distinct from the restored U-Boot's `loady`
RAM receiver. The latter copies a validated serial stream to an explicit
RAM address and does not directly erase or program flash. Its address and
complete RAM ownership still require review, and transfer success alone
does not authorize execution. The old `xmodem` path must not be used as a
recovery assumption for this port.

The separately built minimal RAM console from `ram_boot.py` subsequently
booted Linux 6.18.63 and reached the actual firmware's BusyBox 1.37.0 shell.
The 1,920,222-byte uImage was transferred with stock U-Boot `loady` to
`0x81000000`; its on-device CRC32 was `2293c59a`, matching the local image.
Its complete kernel extent, loader heap, stack, PBO reservations and
argument tables were reviewed before execution. NOR was detected as
read-only, and no persistent storage was mounted. Optical activation
remained inhibited. This narrower result is recorded separately from
restoration and does not qualify the full installed OpenWrt system.
