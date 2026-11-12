# Modular networking on the HG1

The HG1 profile builds IPv6, the Ethernet bridge and AF_PACKET as modules. This originally moved code out of the constrained stock kernel bank and into SquashFS; the current single-image layout has a larger kernel region. Actual binaries and the final image report establish capacity, not the configuration choice alone. Modules still consume RAM after loading.

## Configuration and dependencies

`package/kernel/linux/modules/hg1-network.mk` packages `ipv6.ko`, `bridge.ko` and `af_packet.ko`, together with `libsha1.ko`, `llc.ko` and `stp.ko` when those dependencies are modular. Installation requires IPV6, BRIDGE and PACKET to be `m`.

The hidden `KERNEL_IPV6` symbol is a tristate. It becomes `m` when the HG1 profile and this package are selected; other profiles retain the value derived from `IPV6`. Userspace keeps `CONFIG_IPV6=y`. This distinction matters because OpenWrt's `kconfig.pl m+` merge retains an earlier `y` over a package's requested `m`. The build therefore requires HG1 to be the only selected device in the subtarget, whose images otherwise share one kernel.

The `nf-reject6` and `nft-fib` packages conditionally depend on the HG1 network package because their IPv6 modules use its symbols. The rootfs inspector checks the dependency closure of every included module, as well as ELF architecture and kernel version.

## Early loading

DHCP and PPPoE discovery need AF_PACKET. The standard procd module loader loads it before preinit and before netifd starts. AUTOLOAD priority 08 with the boot flag generates both `modules.d` and `modules-boot.d` entries. The ordinary loader resolves dependencies and is also invoked by the boot service before netifd, whose start priority is 20. There is no additional network service or custom insmod loop.

`VLAN_8021Q=y` remains built in because `gpon_edge.o` and `rtl9602c_eth.o` call VLAN helpers directly. GPON and Ethernet initialization also remain built in because they share PBO setup. The static audit found no direct references from those drivers to IPv6, bridge, LLC or STP implementations. The Kconfig condition `IPV6 || IPV6=n` requires bridge to be modular when IPv6 is modular.

`CONFIG_PACKET=m` is set in both the HG1 fragment and package. No `KERNEL_PACKET` override changes it. AF_PACKET is the socket family used by discovery clients, not the Ethernet device layer itself. The previous AF_PACKET object's only global symbol, `fanout_mutex`, was consumed only by PACKET_DIAG, which is disabled. A module loading failure would still prevent DHCP and PPPoE discovery on the actual board.

## Evidence and limits

`reports/modular-network-staging-tests.json` records eight local configuration, merge and source-reference checks. `reports/modular-network-dependencies.json` records built module dependencies when regenerated. `reports/packet-module-staging-tests.json` preserves the PACKET merge, early loading and temporary olddefconfig checks from the earlier pass4 build. That pass's AF_PACKET object contained 32,380 bytes of text, data and BSS; this is neither compressed image savings nor final bank fit.

The current `inspect_rootfs.py` result checks the modules actually included in SquashFS, while `bank-fit.json` measures complete payloads. The image includes the APK executable and uclient for signed application updates, with the standard LuCI Software page. Generic rolling feeds are disabled; matching packages accompany the firmware. It includes mbedTLS/libustream for LuCI HTTPS and the device-local certificate generator. The optional Mongoose application retains its own TLS implementation but is disabled by default to conserve runtime memory. Physical module loading and memory use remain untested. The Malta control kernel builds the selected networking components in, so its userspace tests do not qualify the HG1 module loader or driver initialization.
