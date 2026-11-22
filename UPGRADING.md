# Moving the port to another OpenWrt revision

The application packages, board support and Linux compatibility changes have different update requirements. LuCI views, UCI configuration and userspace services live in ordinary OpenWrt packages. Existing upstream files are changed through explicit patches; new files are kept separately. This lets an update retain upstream improvements without replacing whole files with copies from an older snapshot.

The active base is recorded in `upstream.lock.json`. The LuCI and community package feeds have separate revisions in `overlay/tools/tenda-hg1/luci-feed.lock.json`. A branch name is useful when evaluating upstream development, but a reproducible firmware build must record the exact commits and kernel sources used. The current base is OpenXpon's OpenWrt fork, which supplies RTL9602C and Lexra support. Selecting an official OpenWrt release does not by itself provide those platform components.

## Prepare a candidate

From this repository, run:

```sh
python3 prepare_upgrade.py /absolute/path/to/hg1-candidate --ref main
```

The reference may be an upstream branch, tag or full commit ID. The destination must not exist. The tool fetches the pinned baseline and the requested revision from the repository recorded in the lock file, then creates a detached checkout in `hg1-candidate/source`. It records the resolved commit in `hg1-candidate/upgrade-report.json`. The active lock, existing build directories and connected device remain unchanged.

The tool verifies the published patch and additive-source hashes before preparing the candidate. It integrates each patch group by file, applying changes directly when possible, recognizing changes already present upstream, and otherwise using Git's three-way merge with the original upstream blobs. This also handles a group whose file removal has already been accepted upstream while its remaining edits are still needed. An upstream file newly occupying an additive path is reused only when its content matches. If its executable bit differs, the declared port mode is applied and recorded as `mode_adjusted`. Different content is reported for review before patching, so a new upstream implementation cannot be silently overwritten.

`source_ready` means that source integration completed. The command exits with status zero and leaves changes uncommitted and unstaged, ready for inspection. It does not mean that the candidate compiles, fits flash, preserves the package ABI or works on the device. For the unchanged baseline, the tool also verifies every resulting file against the source manifest.

`review_required` returns status 2. The report identifies the colliding files or patch, and any merge conflicts remain in the candidate's working tree and index. Review that independent checkout before proceeding. The tool stops at the first conflicting patch group; later groups have not been applied. It never resolves a conflict by choosing an entire old file. Fetch failures, missing inputs and integrity errors are recorded as `integration_error` when the destination has already been created.

## Validate and adopt a revision

Review the candidate's diff against its resolved upstream commit. Linux compatibility changes are version-specific: a backport already present in a newer kernel may need removal, while changed kernel APIs may need an adapter. The optical, packet-policy and storage interfaces must remain consistent with their consumers. A clean textual merge cannot establish those properties.

Run the component checks and a complete build in the candidate tree, using its intended feed revisions. Recheck the generated image's size, partition layout, boot arguments and package dependencies. Exercise the real userspace with the QEMU laboratories, then use the separate RAM boot procedure for physical validation before considering installation. Kernel modules must be rebuilt for the exact kernel ABI. The original bootloader, per-unit calibration and saved configuration retain their separate preservation requirements.

Only adopt the revision after reviewing that evidence. Update the upstream lock and, when intentionally changed, the feed lock and kernel source records. Export the candidate's uncommitted changes with `export_overlay.py` after its HEAD matches the new lock. Regenerate the source manifest, reconstruct another clean tree with `prepare.py`, and publish the source change as a verified commit. This keeps the adopted base explicit and prevents an experimental candidate from silently replacing the working build.

The prepared tree contains the portable RTL8290B sources at the provisioner and kernel paths. Edit them in `package/utils/gpon-provision/src` and run `python3 tools/tenda-hg1/sync_optics.py` from that tree before export. The exporter checks that the two inputs agree and records one shared source for both destinations. A kernel-version directory change can reuse the same sequencer source.

Applications can still be updated independently through the matching signed package feed. A firmware update is necessary when the platform or kernel changes. The aim is to keep version changes to source integration and validation, while limiting manual edits to actual upstream conflicts or interface changes; compatibility across arbitrary releases is not assumed.

## November 2026 source integration trial

On 15 November, OpenXpon commit `eb765c2` was 58 commits ahead of the 12 November pin `17e9e83`. The trial applied 51 of the 59 modified upstream files directly, merged two with Git's three-way merge and found one change already upstream. Five files still need resolution in the OMCI database, virtual PON interface, GPON driver, Ethernet driver and L34 traffic control. The kernel and platform patch groups applied directly. The package group merged in a separate checkout after the main trial stopped at the network conflicts. [Source integration record](reports/upstream-compatibility-20261115.json) · [OpenXpon changes](https://github.com/alphaonex86/openwrt/compare/17e9e8348e529798e09430a290796ec37ebb1290...eb765c2e1a4d4d5b6aee6734dc318472026d8bc8)

Official OpenWrt `main` and `v25.12.6` did not apply any of the four patch groups directly. Both have Realtek switch targets and lack OpenXpon's `realtek-luna` and `gpon-common` trees. Bringing the HG1 to either official base requires the platform, Lexra toolchain support and GPON drivers. The 25.12.6 kernel is Linux 6.12.112. Porting to its kernel series also changes driver interfaces. For example, `gpiod_set_raw_value()` returns `void` in Linux 6.12 and an error code in Linux 6.18. The HG1 driver uses that return value while checking the transmit inhibit. [OpenWrt 25.12.6 announcement](https://lists.openwrt.org/pipermail/openwrt-announce/2026-October/000090.html) · [Linux 6.12 GPIO API](https://github.com/torvalds/linux/blob/v6.12/include/linux/gpio/consumer.h) · [Linux 6.18 GPIO API](https://github.com/torvalds/linux/blob/v6.18/include/linux/gpio/consumer.h)

## Clean upgrades and GPON emergency state

The HG1 target updater stages an empty configuration archive and an empty package list for `sysupgrade -n`. On the first boot matching the staged firmware hashes, the restore hook removes the previous overlay upper and work directories. The device-local GPON emergency state stays at the root of the JFFS2 volume. The normal update with configuration uses the existing archive and package handoff. Both paths stop before firmware writes if JFFS2 cannot be mounted or the handoff cannot be staged.

The native suite exercised the updater with a faulting MTD model. The MIPS Malta test ran the new staging and restore functions on a 1,664 KiB JFFS2 guest volume with a committed synthetic GPON disable. A mismatched kernel left the old settings available. Matching the target removed the old upper and preserved the disable record byte for byte. A complete HG1 flash migration remains to be verified with an image built from this source. The released 3d50139 updater still erases the JFFS2 volume when it runs `sysupgrade -n`. [Clean-upgrade test results](reports/release-qualification-20261122/clean-upgrade-gpon-state.json)
