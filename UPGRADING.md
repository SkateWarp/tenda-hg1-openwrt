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
