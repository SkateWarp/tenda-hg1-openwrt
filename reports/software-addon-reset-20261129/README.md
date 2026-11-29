# Installing optional services on the Ethernet base

The Ethernet image starts with LuCI, networking and 115 installed packages. This test uses LuCI's Software backend to install the optional GPON, OMCI, IPTV and SIP services. It then resets the appliance to confirm that a user can restore the configuration and still use the same installed software.

The guest booted the release SquashFS on a 32 MiB MIPS Malta machine with a writable 1,664 KiB JFFS2 overlay. An isolated Ethernet TAP linked the guest to a local HTTP server containing the 127-package signed feed from the release. The guest had no default route to another network. The test opened the LuCI login page over HTTPS, refreshed the index, listed the available applications and called the same `/usr/libexec/package-manager-call install` backend that the Software page uses. APK checked the normal feed signatures, resolved dependencies and executed its install scripts. The test invoked the backend directly, so it does not exercise browser clicks in the Software form.

Starting with `luci-app-hg1` brought in the optical driver, provisioning support and PPPoE Discovery. The test then installed IPTV, the SIP proxy, the SIP NAT module, the optional management application and the OMCI editor. APK also installed `libpthread`, a declared dependency of the SIP proxy. The resulting system contained every package in the full image, both optional SIP packages and `libpthread`.

The test changed the hostname, assigned a synthetic GPON identity override and enabled the voice service in UCI. It requested a reset using `/libexec/hg1-factory-reset -y` and booted the same writable disk again. All 127 package names and versions matched the pre-reset inventory. The GPON module's ELF digest also matched the release composition manifest. LuCI answered over HTTPS, the GPON status RPC responded, the hostname returned to `OpenWrt`, the synthetic identity override cleared and the voice service returned to its disabled default. Optical service was disabled. The guest reported 620 KiB available on the overlay both before and after the reset.

The guest used a substitute Malta kernel. It can test package transactions, persistence, LuCI and user-space service registration. The RTL9602C kernel modules require the board kernel to load. Physical module behavior, optical registration and power-loss recovery require separate tests on the HG1.

The machine-readable receipt records both input digests, the feed digest, the additional package versions and the space available on the writable overlay. [Test receipt](qualification.json)
