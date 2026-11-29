# Ethernet link reporting and panel controls on the HG1

The HG1 has one RJ45 jack on gigabit switch port 1. The preceding r20 image reported speed and duplex for port 0, the unconnected Fast Ethernet PHY. A working gigabit link could therefore have an unknown speed in LuCI. Both new images select port 1 when the driver attaches. The live MAC status of that port supplies speed and duplex to ethtool, netifd and the sysfs files read by LuCI. A disconnected jack reports unknown speed. The aggregate Ethernet carrier still has its existing meaning, and the new default does not change PHY negotiation or packet forwarding.

The change lives in the board device tree and the built-in switch MIB driver. Boards without the optional property retain their original default. A user can still select a different copper port through the existing ethtool PHY address setting. Installing the optical module alone leaves the original built-in port selection in place. [Original driver change](https://github.com/SkateWarp/tenda-hg1-openwrt/commit/92b2cb90ce6bdbbc533cc5ee74ba44fd8016f325)

## Panel ownership by profile

| Indicator | Full image | Ethernet-base image |
| --- | --- | --- |
| PWR | Standard LuCI control as `green:power`. The generic GPIO LED driver uses active-low GPIO41 and the default-on trigger. | Same driver and control. |
| LAN | Standard LuCI control as `lan`. The `switch-link` trigger follows copper port 1 link and activity. Manual brightness and ordinary triggers use the selected channel’s force bits. | The Ethernet driver works independently. The software that registers the switch LED and its LuCI trigger is optional. |
| PON | `green:pon` blinks in O2 through O4 and stays on in O5. A later change in registration state can supersede a manual brightness selection. | The optical package supplies this indicator. |
| LOS | `red:los` blinks when loss of signal is detected. Its next alarm transition can supersede a manual setting. | The optical package supplies this indicator. |

The full profile’s GPON driver owns the Realtek switch panel registers. The Ethernet-base profile includes `kmod-leds-gpio` and the standard LuCI LED form. Controlling the three switch-backed lamps from that profile requires the optional `kmod-hg1-gpon` and the LuCI switch trigger supplied by `luci-app-hg1`. A lamp that the bootloader initialized may continue to light with no Linux control present. The automatic LAN brightness readback reports an active link and does not sample individual traffic pulses.

An earlier RAM image on the physical HG1 lit the LAN lamp on an active link. The operator also saw the green PON and red LOS indicators turn on when forced. The software tests for this candidate exercised the switch trigger and force ownership on native Linux and big-endian MIPS. They also covered link down, 100 and 1,000 Mbit/s, duplex and port reselection without PHY writes using the production link-settings functions. A physical check of all four indicators, including manual PWR and LAN control, together with speed, duplex and a cold NOR boot, remains pending. [Previous physical LAN observation](../panel-migration-20261115/lan-qualification.json) · [Previous optical indicator observation](../panel-migration-20261115/physical-panel.json)

Chrome exercised the standard LuCI form in each exact SquashFS running under a substitute MIPS Malta kernel. With synthetic LED class files, the full profile saved settings for LAN, PWR, PON and LOS. The base UI saved PWR with its stock trigger and no optical plugin. Both guests retained the settings after reboot. Separate factory-reset tests opened the LuCI login on all four boots. The full profile retained its 124 packages and reset its voice setting. The base retained its separately installed discovery package after reset.

## Kernel and installation artifacts

This build uses the OpenXpon snapshot at `17e9e8348e529798e09430a290796ec37ebb1290`, Linux 6.18.63, optical driver r20, gateway policy r23 and IPTV r13. Both SquashFS files and the 127-package feed match the preceding signed candidate byte for byte. The full image includes 124 packages. The Ethernet-base image includes 115 and starts with Ethernet and LuCI.

| Artifact | Bytes | SHA-256 |
| --- | ---: | --- |
| Board kernel | 1,348,485 | `48796d54187494ba3d33e72ca99d0e623491c6dca2d2a9245ae8952bdbcd93af` |
| Full sysupgrade | 5,386,495 | `565d952dcdf2e75abc3919d3da22fc36309884ca1a1cb33a70c269cfb11083e8` |
| Ethernet-base sysupgrade | 5,058,815 | `35e2ed50f61f2929cf7f6ecc7acb84398e02ba879fef6e5b65be5601398ac341` |
| Full stock-layout migration | 7,905,280 | `29f71fdf848fe26c3bf7386a188186cb83ee5e4e1928920e3fdf35425d6d007b` |
| Matching feed archive | 5,493,001 | `4379cfd4cd2e6e654fa92dc0e1fac110eb718dc188ead92e3a68182ffaba8f36` |

The original 834-object kernel link, board DTB, LZMA stream and U-Boot header reproduced the preceding signed kernel exactly. Two links of the corrected kernel produced identical bytes. The DTB gained only the physical port selection. The sysupgrade and migration containers also reproduced exactly. All 5,501 kernel exports remained available. The 1,356 distinct imports from the 65 full-profile modules resolve against this kernel and the packaged modules, including all 170 imports of the r20 optical driver.

The kernel has 789,627 bytes left in its partition. The full and Ethernet-base root partitions have 32,638 and 361,696 bytes free, respectively. The migration occupies NOR `0x076000` through `0x7fffff` and initializes the 1,664 KiB user volume. The original U-Boot, both boot environment sectors and the factory configuration are outside this write range. The installer checks used synthetic flash. Existing r20 physical optical restart, ISP half-bridge and PON hardware NAT qualification are separate field tasks. [Preceding signed image qualification](../r20-policy23-candidate-20261129/README.md)
