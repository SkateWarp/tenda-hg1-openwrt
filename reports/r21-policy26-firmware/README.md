# HG1 firmware with port policy 26

The full and Ethernet-base images run Linux 6.18.63 with the same board kernel and device tree as the r21 firmware with port policy 24. Both include port policy 26 and HG1 base files `1~17e9e83-r3`. The full profile contains 126 packages, including the r21 optical module, LuCI app 40, gateway services 14 and IPTV 14. The 117-package Ethernet profile provides management, LuCI and the PPPoE half-bridge editor. Optical support is available separately from the matching feed.

The normal sysupgrade from an existing HG1 OpenWrt installation updates the kernel and root filesystem. The bootloader, both environment copies and the factory configuration are outside its write range. The package format and kernel ABI match the deployed r21/policy 24 image. A separate stock migration image is provided for the original partition layout.

Port policy 26 carries the IPv4 PPPoE software flowtable correction. The HG1 base files and port policy together preserve the management address, PPPoE configuration and explicit WAN startup state when first-boot defaults run after an upgrade. The base-files package also preserves these settings during normal package replacement. It retains the empty `/rom` mount directory. An earlier test package tried to write its placeholder file into the read-only mounted SquashFS and both policy 24 profiles returned an APK error.

## Qualification

Two independent APK installations per profile produced identical SquashFS files. Packaging them twice reproduced the kernel and rootfs contents of each sysupgrade, the full stock migration image and the matching feed archive. The full filesystem occupies 4,036,286 bytes and leaves 26,946 bytes in its partition. The Ethernet filesystem occupies 3,703,940 bytes and leaves 359,292 bytes. The feed contains 129 natively signed APKs and a signed index. The separately distributed base-files and port-policy APKs are byte-identical to their copies in the feed.

Each exact SquashFS booted twice in a 32 MiB MIPS Malta guest. The guests served the LuCI login page, ran the production factory-reset procedure, restored defaults and retained their installed packages. On the Ethernet profile an extra package installed before reset remained available afterward. The full profile's module digest matched that of the signed r21 optical driver. MIPS Malta substitutes for the HG1 hardware in these tests.

Two further guests started from the sealed policy 24 filesystems and used the new signed index to upgrade the packages normally. Both retained the synthetic PPPoE credentials, chosen WAN startup state and custom management settings. The package database reopened with the expected versions on both profiles. Four archive tests ran the deployed writer against the new sysupgrade image and the candidate reader against the resulting journal. Retained and clean updates verified both payloads and preserved the protected ranges and existing optical-disable record. A full-profile MIPS guest also ran the complete first-boot defaults using the deployed writer and the new reader with saved, partial and clean configuration.

The optical module and kernel come from the previous signed r21 candidate. Optical stability, hardware NAT, front-panel behavior and installation of this particular build on the physical HG1 require separate field evidence.

The exact image digests and verification records are in [the qualification receipt](qualification.json).
