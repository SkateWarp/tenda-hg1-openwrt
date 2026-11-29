# Paired switch panel firmware

This optional build adds LAN activity control to the Ethernet base. The built-in RTL9602C Ethernet driver owns the LAN, PON and LOS switch channels. Power uses the existing GPIO LED driver. The base can select hardware link/activity or a manual setting for LAN. Installing the matching optical module adds registration and loss-of-signal triggers. The standard LuCI LED page gets its three trigger definitions from a small independent package.

The images use OpenWrt snapshot `r0-17e9e83`, target `realtek-luna/taroko`, and Linux 6.18.63. The full profile contains optical package r21, LuCI optical settings r38, port policy r23 and IPTV r13. The Ethernet base contains 116 packages and the full image contains 125. The existing copper-port candidate remains the primary build.

## Pairing and upgrade

Both profiles pin the native OpenWrt kernel package to ABI `d4749ed303dfa4cc408c268969ab1f88`. The real kernel configuration differs from the previous build by one enabled board feature. All 67 packaged modules came from the matching build. Sixty-six reproduced their prior stripped payload exactly. The new optical module resolves all 177 imports, and its executable section matches an independently compiled control.

With both signed feeds available, APK rejected the old optical package on both new image profiles and the new package on both old profiles. The package database and requested package set were unchanged in each case. Installing and removing the matching package on the new Ethernet base preserved the standalone LAN selector. The matching feed contains 128 signed packages and a signed index.

A sysupgrade keeps supported user configuration and records user-installed package names for reinstallation. An upgrade fixture with the real scripts rejected archived kernel modules, the old APK database and the old world file. Both firmware profiles fit the stock single-slot layout. The migration starts at `0x76000` and excludes the bootloader, both environment regions and factory configuration. The full filesystem has 31,130 bytes free in its partition. The base has 361,148 bytes free. Both use the same legacy U-Boot kernel image, with 788,355 bytes free in the kernel partition.

## Offline verification

Two clean native APK transactions from each signed predecessor SquashFS produced identical filesystems per profile. Both transactions installed the new kernel pin, kernel-dependent packages and LED selector through the normal resolver. The full profile also installed the matching optical package and optional LuCI app. The signed package feed and each embedded per-module payload were checked against the products of the native MIPS build.

The exact SquashFS images each booted twice under a big-endian MIPS Malta kernel, using a writable JFFS2 overlay sized to the board. Both profiles served the LuCI login over HTTPS. A factory reset restored configuration defaults and retained the installed package versions. The base also retained a signed add-on installed before its reset. The gateway services started as expected in the full image.

A separate Chromium run on the exact Ethernet base opened the standard LED form. With synthetic LED class devices, the real LuCI RPC offered the switch trigger on the LAN device, saved switch-link for LAN and default-on for power, and restored both UCI selections after an orderly guest reboot. Physical copper speed, link transitions, LAN and power output, optical indication, and cold NOR boot remain pending. The Malta kernel supplies the guest CPU platform for these userspace tests.

## Local artifacts

The local bundle contains separate full and Ethernet-base sysupgrade archives, the full stock-loader migration image, the matching signed APK feed and the qualification receipts. Each flashable artifact has a detached signature. The signed bundle manifest covers the complete set.

| Artifact | SHA-256 |
| --- | --- |
| Full sysupgrade | `f825f0a1be03db584aa9486d3052ccad1c2fe9259d421ff691e0594122f717dc` |
| Ethernet-base sysupgrade | `f7be93bae6d4a8ca55780aa0890e33b3bac62cea5590f0c1f88f3cb040f1cddd` |
| Stock-loader migration | `7ce4a5edfb412093e1604146e7f373d8d0edd6d2d81864af9390b15e28221b76` |
| Signed APK feed archive | `f032ae1fce0c66a9400a828778cf978c313398cb0967f6e7787371ef7c9d0704` |

See the [source and LED channel assignments](../switch-panel-ownership/README.md) and the [earlier copper-port candidate](../r20-copper-candidate-20261129/README.md).
