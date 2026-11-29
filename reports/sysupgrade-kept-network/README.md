# Preserving the management network across sysupgrade

On the full r21 image with port policy 24, restoring a saved configuration and then applying the first-boot defaults changed the management IPv4 address to `192.168.1.1` and set `network.wan.auto=0` on a previously enabled PPPoE interface. The archived settings were intact after extraction. The board defaults applied the factory values a second time when the new overlay started.

The corrected restore path records which of the network, firewall and system configuration files came from the verified backup. The two board defaults use that information to leave their saved settings in place. When a backup omits one of those files, the new image still supplies its normal settings. OpenWrt removes the temporary markers when it commits the first-boot defaults. Its normal configuration migrations continue to run. The combined source assigns port policy 26 to these defaults and also carries the qualified release 25 PPPoE flowtable change. The next firmware build must include its target base files and port policy 26 together.

## Verification

A 32 MiB MIPS Malta guest ran OpenWrt's `uci_apply_defaults` with the complete defaults directory from the full r21 SquashFS, the corrected board scripts and the real UCI tools. The fixture restored synthetic backups through the corrected journal reader onto temporary storage. With the usual bridge name, the guest kept the custom management address and prefix, tagged PPPoE device, MTU, enabled WAN and IPv6 interface settings. With a renamed bridge, it kept the same management settings and the deliberately disabled PPPoE interface. Both cases kept explicitly configured firewall and console settings.

A network-only backup preserved DHCP management and PPPoE while applying the factory console and firewall defaults. A clean upgrade returned to the factory management address with an inactive WAN. All four cases consumed the temporary markers. The guest then rebooted cleanly. A separate compatibility check created both retained and clean journals with the unmodified r21 upgrade script and successfully restored each with the corrected reader.

The pinned source tree was reconstructed with `prepare.py`. All 80 host tests passed. They exercised the upgrade journal, package replacement and network policy, including malformed backups and first boot with each group of saved settings. The signed r21 firmware with port policy 24 supplied the baseline. A physical retained-settings upgrade to a future image containing the change is still pending.

The input hashes and test results are recorded in [the qualification receipt](qualification.json).
