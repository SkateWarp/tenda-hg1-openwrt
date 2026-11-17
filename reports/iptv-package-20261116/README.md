# Installable IPTV support

The Ethernet management image and the signed APK index were built from 8519243f97814b588ececcf53ab7e418c12c57db. The routed service settings and the multicast proxy have separate packages. Installing the IPTV package also installs the settings package when needed. The Ethernet base leaves both optional.

The MIPS Malta test starts with the prior signed gateway package and an enabled IPTV profile. It verifies migration to the split packages, proxy withdrawal on removal, direct bridging on the released VLANs, safe reinstall with the direct bridge in place, activation once those VLANs are available, and retention of the installed package versions across factory reset. HTTPS management responds after each change. The control kernel supplies Ethernet interfaces and the test supplies the board name and optical sysfs values. The target APK scripts and routed services run in the guest.

Storing the eight optional APK payloads left 112 KiB free in the 1 MiB JFFS2 overlay. The storage measurement uses APK with scripts disabled. The full-overlay reset test kept all eight versions and the optical module bytes while restoring the packaged configuration. Live OLT behavior and flash validation on the HG1 remain pending.
