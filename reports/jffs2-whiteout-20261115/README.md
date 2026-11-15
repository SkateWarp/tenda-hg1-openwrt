# JFFS2 whiteout inode lifetime

The OpenWrt JFFS2 whiteout extension unlocks a newly created inode without transferring its creator reference to a dentry. Removing that whiteout leaves an unlinked inode referenced. The overlayfs mount-time rename probe is enough to retain one such inode. Repeated whiteout renames accumulate references. A read-only remount then returns `EBUSY`, and unmount reports `VFS: Busy inodes after unmount`. [Pinned whiteout extension](https://github.com/alphaonex86/openwrt/blob/17e9e8348e529798e09430a290796ec37ebb1290/target/linux/generic/pending-6.18/140-jffs2-use-.rename2-and-add-RENAME_WHITEOUT-support.patch)

The additive kernel patch releases the creator reference with `iput()` after unlocking the whiteout inode. Ordinary node creation transfers its reference through `d_instantiate_new()`. The regression fixture exercises both paths. The patch is carried in `target/linux/generic/pending-6.18/142-jffs2-release-whiteout-inode.patch`. [Kernel patch](../../overlay/target/linux/generic/pending-6.18/142-jffs2-release-whiteout-inode.patch)

The original Malta kernel reproduced the read-only remount failure and busy-inode warning on a dedicated JFFS2 device after 64 whiteout creations and removals. The actual procd upgrade handoff reproduced both failures on the root overlay. Rebuilding that kernel with the lifetime fix passed both cases with the same HG1 SquashFS. All sixteen checks passed, including an ordinary node, a synchronous unmount, a saved file after remount and configuration after a fresh VM boot. The standard upgrade stage2 script ran in both handoff cases. [Original kernel](before.json) · [Corrected kernel with the same rootfs](same-rootfs-fixed.json)

The rebuilt HG1 image passed packaging, partition geometry, loader bounds and staged-source verification. Reconstruction matched all 1,130 recorded build inputs, and the 116 matching APKs and index passed signature verification. Its exact rootfs passed the JFFS2 suite, 39 LuCI browser checks, 24 network checks and five checks of the saved OMCI profile. The network laboratory exercised routed PPPoE, NAT, reconnect, management filtering, VLAN passthrough and translation in both directions. [Image structure](package-check.json) · [JFFS2](qemu-jffs2.json) · [LuCI](qemu-luci.json) · [Network](qemu-network.json) · [OMCI profile](qemu-omci-mib.json)

The manifest regression fixture now stages the standalone OMCI editor and its shared ABI header alongside the other compiler inputs. Its ten checks pass, together with twelve upgrade-script checks and thirteen source-upgrade preparation checks. [Manifest tests](manifest-tests-fixed.log) · [Upgrade tests](upgrade-tests.log) · [Source preparation tests](prepare-upgrade-tests.log)

The filesystem laboratory boots the real HG1 userspace with a Malta MIPS kernel and virtual storage. The handoff uses a validator restricted to one synthetic image path and a RAM payload that reports the mount state and reboots. A dedicated second medium isolates the direct JFFS2 test. The helper accepts an explicit rootfs argument so the kernel comparison can use identical filesystem bytes. From a prepared tree, run the following with the intended Malta kernel and rootfs.

```sh
python3 tools/tenda-hg1/qemu_jffs2.py \
  --kernel /absolute/path/to/malta/vmlinux \
  --rootfs /absolute/path/to/unsigned-rootfs.bin \
  --output /absolute/path/to/a-new-test-directory
```

The running HG1 accepted the exact image through its installed `sysupgrade -T` entry point. A current private rollback snapshot matched all seven live NOR partitions and the same boot. Installation of this build on the HG1 and an exchange with a live OLT are pending. [Build and signatures](openwrt-build.json) · [Source reconstruction](source-verification.json) · [Installed updater preflight](installed-upgrade-check.json) An existing OpenWrt issue records the same warning during sysupgrade on another platform. [OpenWrt issue 25025](https://github.com/openwrt/openwrt/issues/25025)
