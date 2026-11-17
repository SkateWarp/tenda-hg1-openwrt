# Testing the HG1 firmware with QEMU

The physical HG1 kernel does not boot on the available QEMU MIPS machines. The actual HG1 userspace can boot with a separate Malta control kernel that emulates its Lexra TLS access. These are different tests, and neither qualifies the HG1's peripherals.

## Unmodified kernel and userspace attempts

```sh
python3 tools/tenda-hg1/qemu_firmware.py
```

This command tries the built HG1 ELF without modification on big-endian MIPS with CPU 4Kc and 32 MiB RAM. It also executes BusyBox extracted from the actual SquashFS with its loader and libc. It never runs target init on the host, connects to an ONT or creates a network connection. Commands, hashes and bounded traces are saved under `artifacts/hg1/qemu/`. The result records an attempt, not a successful boot.

Malta rejects the overlap between its PROM at physical `0x2000` and the HG1 ELF segment, before Linux executes. The real SquashFS is requested as a read-only medium; it is not replaced with a Malta distribution. MIPSsim reaches `kernel_entry`, `start_kernel` and `prom_init`, then a write to RTL9602C interrupt MMIO at `0xb8001300`, physical `0x18001300`, raises a bus exception because that peripheral is absent. It does not reach init.

The extracted BusyBox loader starts under qemu-mips but terminates with SIGILL at `0x40634000`, Lexra `mflxc0 $3,$8`, which musl uses for its thread pointer. It does not reach the requested echo. Installed QEMU 4.2.1 provides no RLX5281/Lexra/Taroko CPU or RTL9602C machine. Its 4Kc shares a big-endian MIPS32 instruction subset but has a different CP0, MMU and exception model. The [QEMU MIPS documentation](https://www.qemu.org/docs/master/system/target-mips.html) and [CPU definitions](https://github.com/qemu/qemu/blob/master/target/mips/cpu-defs.c.inc) were also checked for an exact model.

The component tests that pass under qemu-mips use minimal syscall harnesses. They do not exercise target musl/TLS or the board's NOR/SPI, interrupts, timers, GPIO/I2C, Ethernet/DMA, GPON or RTL8290B hardware.

## Actual rootfs with a control kernel

OpenXpon's virtual target already supplies `CONFIG_MIPS_LXC0_TP_EMULATE`, which handles the thread-pointer instruction in the kernel's reserved-instruction path. The control build uses Malta, CPU 4Kc, MIPS32r1 big endian and the exact HG1 SquashFS, checked by SHA-256. Of 32 MiB guest RAM, 28 MiB is managed by Linux. The exact rootfs is copied to a read-only VirtIO disk and padded to a 4 KiB boundary without changing the source image. A separate private 1 MiB file is exposed through VirtIO block and block2mtd for JFFS2. Network devices are VirtIO. This replaces the earlier RAM-backed rootfs window, whose 3 MiB capacity was too small for the LuCI image.

The Malta kernel is a test instrument and must never be installed on HG1. It is not placed in migration or sysupgrade packages. The physical image retains its RTL9602C/RLX5281 kernel and DTB.

```sh
python3 tools/tenda-hg1/qemu_control.py build --workdir ~/hg1-qc-build --jobs 12
python3 tools/tenda-hg1/qemu_control.py smoke \
  --kernel ~/hg1-qc-build/linux/vmlinux --output ~/hg1-qc-smoke
sudo python3 -B tools/tenda-hg1/qemu_network_lab.py \
  --kernel ~/hg1-qc-build/linux/vmlinux --output ~/hg1-qc-network
```

Output directories must be new. The build copies the patched kernel into an independent tree and cleans only that copy. It requires qemu-system-mips, rsync and the firmware build's toolchain. The network lab additionally requires iproute2, pppoe-server/pppd and BusyBox. It creates and verifies private network, mount and PID namespaces before changing networking. Its TAP devices are never bridged into the host network.

The smoke test checks procd, netifd, uhttpd and rpcd, a writable JFFS2 mount and the LuCI HTTPS login page. Both a saved UCI value and the generated HTTPS certificate must survive an orderly guest reboot. The optional Mongoose process must remain stopped. HTTPS is forwarded only through a dynamic localhost port, with outbound QEMU user networking restricted. These are orderly restarts, not power-cut tests.

The network test runs netifd, pppd, dnsmasq, fw4 and nft from the MIPS image. It negotiates PPPoE on VLAN 20, obtains a LAN DHCP lease, tests NAT, 1492-byte IP packets and TCP/UDP, and forces reconnection with a new address. It then applies the passthrough plan and the exact nft bridge rules shipped in the rootfs, checks management isolation and compares 4,107 frames per direction: VID 1–4094, PCP/DEI, VID 0, QinQ and untagged traffic. It additionally installs the firmware's VLAN rules and checks outer retagging/removal, inner retagging, combined pop/retag, tag insertion, all inner/outer PCP/DEI combinations, unmatched frames and three-tag negative cases in each direction. A router test negotiates PPPoE on local VLAN 30 against a server on provider VLAN 20 and checks NAT through the two directional translations. These cases exercise the target compiler and tc binary. `qemu-network.json` records the actual result beside commands and console logs.

VirtIO `eth1` is renamed `gpon0` only inside the guest. The board identity is not falsified and the hardware gate in `hg1-network apply` is not bypassed. The test exercises `plan`, the exact installed VLAN retirement helper, UCI/netifd and the shipped nft rules; it does not exercise the ASIC policy transition, an OLT, GEM, OMCI, optical power, RTL8290B timing or L34 acceleration.

The control kernel builds networking components in that are modules on HG1. The unchanged rootfs module loader emits errors when attempting to load HG1 modules into the different kernel; the components used by the control test are already built in. The optical provisioner reports that the factory partition is absent on Malta, which is an expected limitation rather than a passing optical initialization.

The serial controller respects BusyBox's 512-byte line-editor limit by uploading long scripts in small quoted chunks. It accepts only a standalone completion marker emitted by the guest, never the command's echo. Earlier preparation failures are retained separately from final results. The QEMU test exposed the PPPoE MTU inheritance defect: an implicit lower device inherited 1492 and left only 1484 for PPP. The HG1 policy now provides explicit 1500-byte Ethernet device settings while preserving the requested PPP MTU.

The system lab also caught a transition issue: stopping PPP and disabling its logical interface still retained the kernel VLAN device, and the first bridge sweep received 4,105 of 4,107 frames. Passthrough now disables the logical WAN sections and retires the saved WAN's verified GPON VLAN device after networking stops, while preserving UCI credentials. The test requires that device to disappear, repeats both frame sweeps, and verifies PPPoE/NAT after returning to router mode. Missing-frame examples are retained when a sweep fails.

The `--pppoe-ipv6` run exercises dual-stack PPPoE. It requires `kea-dhcp6` and `radvd` on the host. On the isolated access concentrator, Kea delegates a documentation prefix and radvd advertises a default route over PPP. The guest applies its shipped router policy. The LAN client configures its IPv6 address and default route from odhcpd advertisements. The test checks the delegated prefix in netifd, the original IPv6 source at the UDP echo service, full-size IPv6 packets and IPv4 NAT. The access concentrator then forces a redial with a different IPv4 address and delegated prefix. The DHCPv6 transactions and routed traffic are captured on its private PPP interface. [OpenWrt IPv6 configuration](https://openwrt.org/docs/guide-user/network/ipv6/configuration) · [Kea DHCPv6 server](https://kea.readthedocs.io/en/stable/arm/dhcp6-srv.html)

```sh
sudo python3 -B tools/tenda-hg1/qemu_network_lab.py --pppoe-ipv6 \
  --kernel ~/hg1-qc-build/linux/vmlinux --output ~/hg1-qc-pppoe-ipv6
```

The `--ipoe-ipv6` mode uses the same IPv6 servers and adds a host dnsmasq server for WAN IPv4. It routes IPoE on VLAN 20 and applies the installed traffic-control rules for direct bridging on VLAN 400. Both capture peers check the bytes of single-tagged and double-tagged frames, including all priority and DEI values. The run lowers the routed WAN through netifd, verifies that both default routes are withdrawn and repeats the bridge test. It then brings the WAN up against a different IPv4 lease and delegated prefix and repeats forwarding checks in both families.

```sh
sudo python3 -B tools/tenda-hg1/qemu_network_lab.py --ipoe-ipv6 \
  --kernel ~/hg1-qc-build/linux/vmlinux --output ~/hg1-qc-ipoe-ipv6
```

## LuCI browser validation

`qemu_luci.py` starts the same userspace and drives a local Chromium browser through the official LuCI login and forms. Pass explicit paths for `--node`, `--playwright` and `--browser`, together with `--kernel` and a new `--output` directory. The test uses a generated synthetic root password and synthetic subscriber values; it never imports a user's credentials or sends telemetry. It checks the standard administration pages, anonymous RPC denial, PPPoE/VLAN settings, mode changes, optical identity validation and telemetry storage. It waits for LuCI's confirmed apply and subsequent page reload before the next edit. A second guest boot checks the saved settings from the command line.

Browser configuration on Malta proves storage and rendering, not execution of hardware-gated HG1 policy changes. The separate network lab checks the generic data path. Test reports include the rootfs hash so that results cannot silently be assigned to another image. Guest overlays contain generated private keys and are excluded from releases.

## Signed application updates

`qemu_packages.py` uses the same actual firmware userspace and a separate private 1 MiB overlay. It takes `--previous` pointing to signed APKs from the preceding candidate, in addition to the kernel, output and browser paths used by the LuCI test. The preceding packages must use the public key trusted by the tested image. The controller copies the packages into its private test directory, prepares one unsigned negative fixture and transfers the previous versions in a single archive over an explicitly forwarded local HTTP connection. This avoids treating QEMU's single TCP character-device connection as a general HTTP proxy.

After installing the preceding versions, the test creates synthetic PPPoE, VLAN, GPON and management preferences. It uses a dummy GPON network interface and temporarily sets the guest's board-name file to exercise the HG1 first-install guard; optical initialization is explicitly disabled. This fixture does not supply hardware, calibration or an OLT. The real package manager must reject the unsigned APK. Chromium then uploads each signed replacement through LuCI's Software page. The controller requires real version changes, checks saved settings and confirms that excluded GPON watcher and discovery services stay absent. A second boot verifies the installed package versions and configuration. The report records the firmware and package hashes. No private guest overlay or signing key is released.
