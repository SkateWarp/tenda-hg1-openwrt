# Completed-receive candidate rollout preparation

The candidate's update controller now captures the current saved configuration before using the existing same-unit backup and sysupgrade procedures. The previous installer compares runtime files with an earlier hash inventory. That inventory cannot validate newly saved identity overrides. The controller replaces those mutable expectations with a fresh read of the saved files while retaining the original protected-partition checks and the preceding physical firmware expectations. No firmware source or image changes in this milestone.

`rollout.py` is specific to the completed-receive candidate, compiled source `daf74ba5f8cf840ced0cb749305b8409ecaa2531` and qualification `f91e54b608bd72c2daa1b2bb6475972d5a8dac79`. It checks the signed manifest against the pinned signing fingerprint, the exact sysupgrade bytes, both payloads and the signed source verification records. It also pins the three entry helpers used by the preceding successful physical update. Their existing local history, access profile and same-unit evidence are prerequisites; this script is not a standalone installer for another device or arbitrary future image. None of these private prerequisites becomes a firmware build dependency.

The local `verify-local` action does not import the device helper chain. Delivery paths, private state and prior evidence are supplied explicitly, keeping credentials, per-unit partition hashes and subscriber configuration out of this repository. The local compatibility copy named `repository-verification.json` must equal the signed qualification verification record byte for byte. It supplies the filename expected by the preceding helper without changing the signed delivery.

```sh
python3 reports/completed-rx-rollout-20261116/rollout.py verify-local \
    --report-dir /path/to/rollout-reports \
    --state-dir /path/to/private-rollout-state \
    --signed-inputs /path/to/checked-signed-inputs \
    --previous-dir /path/to/the-previous-same-unit-update \
    --artifacts-dir /path/to/the-qualified-candidate-artifacts
```

The identity status precondition records an explicit report that editing is finished. It is never inferred from elapsed time or an empty UCI diff. Without that status, device actions stop before local helper imports. The private status file uses `status` equal to `saved_by_user` and `source` equal to `explicit_user_notification`. Synthetic test markers reside in a separate test directory and cannot satisfy the actual site's pending state.

After that report, the backup action requires stopped optics, persistent storage, the expected installed firmware, protected loader/factory data and no uncommitted UCI changes. It reads every current UCI file and the existing runtime inventory before invoking the established complete NOR backup. New configuration files enter the inventory, and the immutable partition expectations remain. The fresh facts and full rollback bytes are kept in the private state directory. The preflight action requires that same boot and matching seven-partition snapshot, then transfers the exact image to RAM and invokes the installed `sysupgrade -T`. It does not launch an upgrade.

The install action reuses the existing passive COM8 capture and single sysupgrade launch. The existing checkpoint is written before command delivery, so uncertain delivery prevents a second launch. An observer must continue from that checkpoint rather than restart the updater. The previous procedure verifies stored payload partitions, protected data, saved files, inhibited optics, Ethernet and LuCI after reboot. Its bounded observation is not a guarantee of physical restart or optical recovery; those checks have not run on this candidate.

Seventeen local checks passed. The real signed candidate was accepted; altered image bytes, a modified signed manifest, changed source metadata, a changed compatibility alias and an altered device helper were refused. Synthetic transport checks cover current identity hashes, additional UCI files, retained immutable expectations, malformed predecessor records and refusal of uncommitted changes. The actual preflight command also refused the still-pending identity status before device helper imports. The lab opened neither SSH nor COM8, took no device backup, and issued no sysupgrade or reboot. This evidence qualifies local preparation only.

The candidate remains the signed revision-2 delivery with sysupgrade SHA-256 `1e1cbee7fb60969446f5b0a9b8f025330b0669ac6083b637da1cf6e1877cc176`. The requested firmware objective remains open: physical startup, fault recovery, O5, OLT OMCI/AES, routed PPPoE/NAT and complete acceleration still require their corresponding device evidence. The independent graceful-shutdown review continues as a separate driver investigation.
