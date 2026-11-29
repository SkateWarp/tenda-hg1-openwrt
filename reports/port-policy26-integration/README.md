# Port policy 26

Port policy 26 combines the routed PPPoE software flowtable correction from release 25 with preservation of the management network and PPPoE settings on sysupgrade. Release 25 identifies the signed flowtable APK. The parallel preservation work produced source only. Release 26 is the first recipe that contains both changes. The matching target base files are also required for restoring saved settings at boot.

The sealed full image selected for the HG1 contains optical driver 21 and port policy 24. Its sysupgrade SHA-256 is `8f3acf8326346b220bf33dbb4444a5f0d889baa25fb63241acd97a6390fe582e`. The field update was staging that image in RAM when this integration began. NOR readback and post-flash boot belong to the field installation record. The r25 APK was exercised in QEMU, and r26 was exercised from source in disposable guests.

## Integration checks

The source preparation tool reproduced the pinned tree and verified its manifest. Both PPPoE flowtable scripts match the qualified r25 sources byte for byte. The target restore function and both board defaults match the previously tested preservation change. The package recipe keeps the r25 install layout and advances the release number to 26. The native APK version comparison orders 26 after 25.

All 82 host tests passed. They cover policy transitions, flowtable eligibility, package replacement, archive checks and restore behavior. A 32 MiB MIPS guest ran the complete first-boot UCI defaults with the combined sources over the policy 24 SquashFS. The guest retained the custom management address and prefix, service VLAN, IPv6 setting, MTU, synthetic PPPoE credentials and chosen WAN startup state on both the original and a renamed bridge. A network-only backup and a clean upgrade supplied the expected factory defaults for unsaved settings.

A second MIPS guest negotiated a real PPPoE session over an isolated VLAN 100 to a software access concentrator. On policy 24 with an IPv4-only WAN zone, the ordinary forwarding path counted all 256 downstream data packets. After loading the combined policy scripts, it counted zero in both directions during the same transfer, after a firewall reload, after software fallback and after PPP redial. Turning software acceleration off restored counts of 258 upstream and 256 downstream. Removing WAN from the firewall zone left the PPP hook absent. These are software flowtable results. Physical GPON and ASIC performance remain separate field measurements.

The release 25 packet measurements and the original restore fixtures remain available in [the flowtable report](../pppoe-software-flowtable/README.md) and [the sysupgrade report](../sysupgrade-kept-network/README.md).

[Integration inputs and first-boot results](qualification.json) and [the per-direction packet counters](pppoe-packets.json) are recorded alongside this report.
