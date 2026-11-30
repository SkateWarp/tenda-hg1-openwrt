# OpenWrt for the Tenda HG1

This candidate uses OpenWrt SNAPSHOT `r0-17e9e83` and Linux 6.18.63. The Ethernet image includes 117 packages and boots to LuCI with the optical driver absent. The full image includes 126 packages with GPON driver r22, port policy 27, the PPPoE half-bridge protocol editor 2 and GPON dashboard 43. Both keep the original U-Boot layout. The matching APK repository is supplied alongside the images. [Integrated package sources](https://github.com/SkateWarp/tenda-hg1-openwrt/tree/574d04e790749c8f8ca0efff858d5cf25f09a3c3)

## PPPoE half bridge

In **Network → Interfaces → WAN**, select **PPPoE half bridge** and set the MAC of the Ethernet client that will receive the negotiated IPv4 address. Under **Advanced Settings**, **Software flow offload for downloads** enables eligible established IPv4 TCP flows on the PPP ingress interface. This option starts disabled. Selecting regular PPPoE returns control to the router-mode settings and preserves the saved half-bridge preference.

The helper checks the selected client's MAC and IPv4 address on upload. The private download table belongs to the current session and is retired when the client or PPP address changes. An existing generic firewall flowtable can cause the helper to keep ordinary forwarding. The CLI reports whether download offload was requested and whether the current rules are installed. The GPON overview shows the saved preference. [Protocol editor and browser checks](https://github.com/SkateWarp/tenda-hg1-openwrt/blob/ff6c7ec7472c43054eb0c8d174f1f218edb0c39f/reports/half-bridge-download-ui/README.md)

```sh
hg1-half-bridge offload-status
```

## Images and qualification

For an HG1 already using this OpenWrt NOR layout, select `full/hg1-sysupgrade.bin` or `ethernet-base/hg1-ethernet-base-sysupgrade.bin` through **System → Backup / Flash Firmware**. The stock migration image has a separate procedure for an HG1 still using the vendor partition layout. The machine-specific bootloader, both environment sectors and the factory configuration occupy the protected range below `0x76000`. The normal upgrade writes the kernel and root filesystem and preserves the writable configuration according to the upgrade choice.

Two independent compositions reproduced each filesystem, packed upgrade image and the stock migration image byte for byte. The full image leaves 23,230 bytes before the configuration partition and the Ethernet image leaves 357,056 bytes. The writable JFFS2 partition is 1,664 KiB in both profiles. Source reconstruction from the pinned upstream revision matched all 448 manifest entries. [Image hashes and partition headroom](images.json) · [Source reconstruction](source-replay.json)

Each exact filesystem booted three times in a 32 MiB big-endian MIPS Malta guest with a substitute kernel. LuCI answered over HTTPS each time. A normal reboot retained a test configuration. A subsequent factory reset restored the defaults and retained the built-in package set. The signed feed was also tested as an upgrade from the preceding r22 images for users who prefer installing the packages through LuCI Software. [Full image boots](full-boots.json) · [Ethernet image boots](ethernet-base-boots.json)

The actual r21 `sysupgrade -T` command accepted both images without force in a MIPS guest presenting the HG1 board identity, partitions and device-tree metadata. The validation left the modeled partitions unchanged. Marking the factory partition writable caused the same full image to be rejected. A separate upgrade test exercised the r21 writer and the candidate's configuration restore script against file-backed NOR partitions. Kernel and root filesystem readbacks matched, and the protected partitions retained their prior hashes. The installed r21 image validates firmware metadata and member hashes. Its image checker lacks `ucert`. Verify the detached release signature separately. [Upgrade validation](r21-upgrade-guest-preflight.json) · [Protected ranges and configuration migration](r21-upgrade-host-upgrade.json)

The physical HG1 last tested here runs r21. On that unit the ordinary half bridge measured about 45 Mbps down and 64 Mbps up on VLAN 100 under the operator's OMCC 0x86 profile. The new optional download path still needs a physical throughput comparison. Subscriber traffic in router mode continues to use the qualified software path. Physical evidence for service-specific downstream classification before hardware NAT is still outstanding. [Physical subscriber-line measurements](https://github.com/SkateWarp/tenda-hg1-openwrt/blob/a48d557900d7786738205ff9d18e2b16d98fd7f9/reports/r21-halfbridge-throughput/README.md) · [Passive switch observation](https://github.com/SkateWarp/tenda-hg1-openwrt/blob/6edbf803cb703308f87678aeccb34957b1a74587/reports/switch-ale-service-index/r21-passive-readback.md)
