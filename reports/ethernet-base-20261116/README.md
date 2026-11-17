# Ethernet base and optional GPON packages

The signed source revision 0640240c1e6610ce5d8956faa8add53e213142d4 built the Ethernet management image and a separate kernel module for the optical driver. The stock-boot image fits the existing kernel, root and settings partitions. The optional APK index contains the optical driver with this image’s kernel ABI, the GPON provisioning and LuCI applications, the OMCI command-line tool, telemetry and the current routed services package. The dependency solver resolves the full set, including PPPoE discovery, from the signed index.

The exact SquashFS booted on the MIPS Malta control kernel. LuCI accepted HTTPS connections over its emulated Ethernet link with the optical package absent. The OpenWrt package manager installed the signed OMCI tool. An ordinary reboot kept the edited settings. Factory reset restored the tool’s packaged configuration while keeping its installed version; LuCI responded again after that reset.

Writing all seven optional APK payloads to the 1 MiB JFFS2 overlay left 112 KiB reported free. That storage test disables package scripts and measures the installed files, so the Malta environment never tries to initialize the physical optics.

The optical hardware, Ethernet bring-up on the HG1 and a live OLT still need device testing. The routed services package still carries IPTV with the current voice routing tools. SIP proxy and SIP NAT are separate development work.
