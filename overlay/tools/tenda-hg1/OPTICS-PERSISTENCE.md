# Optical runtime, persistent configuration and installation

This revision adds per-unit RTL8290B calibration, a JFFS2 configuration volume and migration/update packages while retaining the original bootloader. It is a candidate image. No connected HG1 has established physical boot, O5/OMCI, optical power, reset or power-loss persistence, or sustained PPPoE/NAT/L34 operation.

## Optical ownership and startup

`luna_hg1_optics.inc` exclusively owns HG1 optical register access under `bosa_lock`. It uses the same portable sequence as the host tests, and `sync_optics.py --check` requires byte-identical kernel and provisioner copies. Calibration comes from that unit's `config/rtl8290b.data`, with JFFS2 container and consumed-field validation. Only the required 1,566-byte prefix is exported into a private runtime file. The image contains no other unit's calibration.

Startup holds GPON transmission while staging identity and the digital receiver profile. It then checks chip/revision, reset, A0/A2/A4 configuration, APC, VMPD, APD, RX/TX, user parameters and temperature/voltage limits. Ranging is enabled only after these stages succeed. FSU can require GPON bursts, so its completion check continues after MAC activation and is bounded to 30 continuous seconds in O5. Waiting without fiber in O1 is not an FSU failure.

Supervision follows the factory FSU cadence, refreshes DDMI three seconds after each cycle and checks upstream allocations every five seconds when factory policy requires it. RTL8290B thermal events are polled every 100 ms under the same lock as DDMI; a long acquisition can delay that interval. The Luna GPIO provider has no interrupt domain, so this is polling rather than a native GPIO interrupt handler. Generic capture controls and other models' servo code do not access HG1 optical hardware while this service owns it. Capture uses all 32 word pairs, grouping and the threshold established by the stock routine; it does not invent T-CONT assignments.

An I/O or calibration failure stops ranging, requests TXDIS and power-off, and latches the attempt as failed until reboot. GPIO choices follow the reference firmware, but readback is not proof of optical silence. The stock startup sequence changes the chip's TXDIS control, so polarity, waveforms and actual optical output still require measurement.

`/proc/hg1_optics` exposes cached state and measurements only. Reading it does not access registers. Each channel expires after 15 seconds, and the web interface omits missing, stale or faulted temperature, voltage, bias and power samples. `/proc/gpon_health` independently reports ONU state, LOS and activation; neither record proves OLT registration or OMCI synchronization.

`/etc/init.d/gpon_provision` starts the optical service automatically. The LuCI GPON page configures `gpon.optical.enabled`; disabling it stops the active controller and prevents startup. A healthy reload with unchanged configuration is idempotent. An identity change is saved persistently and marked as requiring reboot, without replaying cold initialization on an active optical device. Restarting an already stopped or faulted attempt also requires reboot. The effective factory or manual identity, OMCC version, OLT mode and service VLAN are validated before any identity parameter is staged. Manual identity never replaces the same unit's optical calibration. Hot replacement of calibration tables or another model's parameters is not supported.

## Flash layout and persistence

The `hg1-stock-single-v2` layout preserves the original bootloader at `0x000000` for `0x040000` bytes, the two `0x002000`-byte environments at `0x040000` and `0x042000`, and factory `config` at `0x044000` for `0x032000` bytes. These regions are read-only in Linux. Kernel `k0` begins at `0x076000` with capacity `0x20a000`. SquashFS `r0` begins at `0x280000` with capacity `0x480000` and is MTD 5. The final `0x100000` bytes, starting at `0x700000`, form JFFS2 `rootfs_data`, MTD 6. The layout ends at the 8 MiB boundary, `0x800000`.

The NOR driver checks JEDEC `68 40 17` and SFDP for BY25Q64AS or ES. It checks BP/CMP protection and suspension, bounds all operations to 8 MiB and rejects writes below `0x76000`. It does not clear protection through status-register writes. Programming uses 256-byte pages, 4 KiB erase units, WEL checks, bounded waits and PIO readback of each page or sector. Inherited SFCR/SFCR2 settings are retained; bus frequency and timing margin remain unmeasured. After transport state is lost, aperture reads are rejected as well. PIO preserves Lexra BPCTL and interrupt state without holding interrupts disabled through the entire program or erase completion wait.

Fstools initializes JFFS2 from its first-boot marker. The HG1 preinit hook checks that the root actually became a writable overlay because fstools can return success after an early mount failure. If necessary, the hook requests temporary RAM storage and checks that result too. LuCI identifies a writable JFFS2 mount at `/overlay`; on physical HG1 this is `/dev/mtdblock6`. The optional legacy interface additionally checks that board-specific node. The Malta test verifies UCI across an orderly reboot using a private 1 MiB block2mtd file; it does not test the physical NOR transport or power cuts.

A normal upgrade preserves the entire existing overlay. `sysupgrade -n` resets it only after payload verification and reinstates the first-boot marker. There is no second recovery slot. A power failure during an update can require reinstalling from the bootloader console; excluding the bootloader from the payload does not make a single-slot update atomic.

## Installation packages and checks

`hg1-sysupgrade.bin` is a tar archive with OpenWrt metadata and kernel/rootfs hashes. It is accepted only on a device whose complete writable layout already matches v2. `hg1-stock-migration.bin` covers only `0x76000..0x800000`. It is not a full-flash image and is not accepted through the Tenda web updater. Initial migration uses the original U-Boot console and changes its boot environment. Instructions with exact lengths and CRC values are generated from the verified binaries.

The updater validates all archive members, hashes and seven partitions before writing. It runs from RAM, writes rootfs before kernel and verifies readback. A failure leaves a RAM recovery console instead of entering the generic updater's unconditional reboot path. Backups of the original unit must be retained outside the ONT to permit stock recovery.

Local tests cover optical I/O failures before and after writes, GPIO and parameter loading errors, sample expiry, FSU, upstream capture, NOR protocol failures, simulated PIO/MMIO, corrupt archives, wrong geometry and failed readback. These establish software behavior under the modeled conditions, not physical optical output, power-loss recovery or throughput.

## Sources

The optical evidence comes from local Tenda 2021, 2022 and V26 firmware; V26 supplies the algorithm contract. [The optical audit](OPTICS-AUDIT.md) preserves version differences. The independent `rtl9602c-linux` implementation, including `rtl8290b-startup.c` and lifecycle audits, provides corroborating evidence. B1 contracts and the independent NOR implementation in `zrvboot-repo` supply protocol evidence and GPL code; ZRVBoot itself is neither included nor installed.

OpenWrt's [preinit and mounting documentation](https://openwrt.org/docs/techref/preinit_mount) and [sysupgrade documentation](https://openwrt.org/docs/techref/sysupgrade) describe the framework. The flash protocol is checked against the [BY25Q64AS](https://byte-semi.com/download/SPI_NOR_Flash/BY25Q64AS.pdf) and [BY25Q64ES](https://www.byte-semi.com/download/SPI_NOR_Flash/BY25Q64ES.pdf) data sheets. [Reference ports](REFERENCE-PORTS.md) explains which external designs informed the HG1 adaptation.
