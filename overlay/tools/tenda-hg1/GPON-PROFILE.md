# HG1 identity and GPON receiver profile

This audit separates two findings. All three archived root filesystems expose the same userspace identity contract, while the 2026 kernel provides a specific receiver-field initialization recipe. It does not establish that the 2021 and 2022 kernels run the same constructor or that their OMCI inventories and optical controllers are interchangeable. The audit is offline: it neither executes dump programs nor accesses an ONT.

The identity-staging work originally ran under a permanent optical hold. The current image retains the ordered staging and readback requirements, then permits activation only after the optical runtime described in [Optics and persistence](OPTICS-PERSISTENCE.md) succeeds. Historical hold-only results are not evidence of a physical connection.

## Evidence from the three firmware versions

`audit_gpon_dumps.py` records input sizes and SHA-256 values in `reports/gpon-dump-comparison.json`. Its 18 checks pass against the archived 2021, 2022 and 2026 copies. It exports only five explicitly enumerated public numeric XML defaults, never serials, passwords, LOID, MAC addresses, certificates or calibration.

The 2021 and 2022 `etc/runomci.sh` files are identical: 6,488 bytes with SHA-256 `4395a9ffb2746f49dfbf6e3a74ddde6e05356f378025c43c906ac18c5a838c7a`. The 2026 file is 6,515 bytes with SHA-256 `dacaab455447573cc500b3fcc6be7be34b472ca8cb32cc67e166142a8171d01c`. Its changes kill the old `omci_app`, wait one second and alter indentation; identity reads and argument mapping are unchanged. That restart procedure is not imported for a proprietary daemon absent from OpenWrt.

`insert_europa.sh`, `insdrv.sh`, `omci_mib.cfg` and `omci_custom_opt.conf` are identical across the three dumps. The first identifies I2C bus 1, IRQ GPIO 29, TXDIS GPIO 13 and TX power GPIO 0. Shared wiring does not establish identical optics or board revisions. `PON_MODE=1` loads `omcidrv`, with an RG path available, but does not describe the physical UNI map. The 64 ME 277 overrides at `0xff00..0xff3f` and opaque option masks are not evidence of 64 ports or a complete reusable OMCI template.

The older `runsdk.sh` files start GPON and `pondetect` without the newer optical-family selection. The 2026 version distinguishes 101/RTL8290B, 204/GN25L95 and 301/UX3320 and uses `bobflag` to choose `pondetect`; it also introduces `pondetect_judge.sh`. Its `rc3` adds `rtkbosa.sh`, that detection script and version persistence. Those writes are not copied into the protected factory-storage path. RTL8290B therefore requires positive identification rather than relying on the HG1 product name alone.

Public defaults agree on `PON_MODE=1`, `DUAL_MGMT_MODE=1`, `OMCI_CUSTOM_BDP=136` and `OMCI_CUSTOM_ME=524288`. They describe archived defaults, not a unit's effective configuration. `DEVICE_TYPE` is 0 in `config_default.xml` and 1 in `factory_default.xml`, so precedence must be resolved before assuming bridge, router or VEIP behavior. The `omci_app`, `omcidrv.ko` and `pf_rg.ko` binaries have different hashes in each version; matching scripts do not establish equivalent implementations.

At lines 215–220, all three `runomci.sh` versions read `GPON_SN`, `GPON_PLOAM_PASSWD`, `LOID`, `LOID_OLD`, `LOID_PASSWD` and `LOID_PASSWD_OLD`. Serial is passed with `-s`; available password, LOID and LOID password use `-p`, `-l` and `-w`. Stock may select the previous LOID fields after a change, which does not justify invented fallback credentials in this port. Device type maps 0/1/2 to bridge/router/hybrid, while dual-management mode maps 0/1/2/3 to disable/enable_wq/enable_bc_mc/enable_wq_bc_mc. No recovered physical UNI inventory justifies replacing the fork's OMCI model with another ONT's inventory.

## Staging and receiver initialization

The HG1 path stages identity in memory while transmission is held. Upstream password and OMCI setters already stored data without activating GPON. Its serial setter also called `luna_activate_locked`, which rejected activation under `gpon_hold` after storing the identity. The HG1 path acknowledges staging without that activation attempt while preserving validation, locking and retirement of prior state. `hg1_identity_staged` describes preparation, not authentication or OLT registration. Credentials come only from the unit's own factory configuration or an explicit manual identity saved through LuCI. Manual fields are validated before staging and are never written into the protected factory partition. The optical calibration still comes from that unit.

`tenda_hg1_gpon_profile.h` defines 24 masked field operations on nine registers, totaling 288 bytes of data. Offsets are relative to `GPON_PHYS_BASE`, as required by `gpon_rd()` and `gpon_wr()`. The fields cover LOS, downstream scrambling/FEC, PLOAM/BWmap filters and CRC, PLEND, GEM timeout, FCS, Ethernet/OMCI PTI and multicast patterns. Every write preserves unrelated bits and requires matching readback. The recipe contains no credentials or per-unit parameters.

The fork already sets `FEC_DET_THRSH=0`; its comment about 1 refers to an earlier bootloader. It also programs Ethernet/OMCI/TDM PTI to `0x11`, GEM timeout to 16 and multicast state when installing OMCC. The HG1 recipe establishes an earlier explicit receiver state and adds fields not initialized equivalently, including PLOAM CRC, BWmap filters and multicast patterns. It does not imply those existing controls were entirely absent.

The caller applies the recipe only to HG1 after confirmed reset and inventory cleanup, with upstream producers closed and before concurrent register owners start. Failed checks stop the sequence without automatic retries. `hg1_rx_profile_staged` reports these fields only, not complete initialization or electrical safety. The stock constructor interleaves upstream work between receiver segments; named phases preserve those boundaries, but this port uses only the receiver projection. Mode/clock selection, global reset, complete inventories, protected upstream settings, AES, automatic PLOAM banks, GPIO and OMCI inventory remain the responsibility of their existing subsystems.

## Independent constructor check

The local `rtl9602c-linux` project's `config/gpon-constructor-lock.json` pins the instruction and descriptor regions consumed by `tools/gpon_constructor_audit.py`. The original V26 kernel hash is `0a6653e78b44c12aa42c1e050b2444f390b8d1d9adeda81a576d2421f23e011d`; that firmware is not distributed here.

`test_gpon_profile.py` compiles the real header as host data and compares it with independently interpreted MIPS instructions. For register states 0, `0xffffffff` and `0xa5a55a5a`, it checks all 24 writes, order, masks, values and final contents of nine registers. Each oracle run interprets 294,335 instructions and stops before automatic PLOAM setup. Negative mutations detect disabled CRC, an overly broad mask, wrong timeout and reordered PTI. The archived report records seven passing checks. It models transport and state, not physical MMIO, timing, calibration, reception or OLT behavior, and does not extend to untraced 2021/2022 kernels.

```sh
python3 tools/tenda-hg1/audit_gpon_dumps.py \
  --v21 '/home/anyelo/Firmware Work/FW tenda 2021' \
  --v22 /tmp/ont-tenda-fw2022-stock-rootfs \
  --v26 /tmp/ont-tenda-fw2026-stock-rootfs \
  --report tools/tenda-hg1/reports/gpon-dump-comparison.json
python3 tools/tenda-hg1/test_gpon_profile.py \
  --evidence-repo /home/anyelo/rtl9602c-linux \
  --report tools/tenda-hg1/reports/gpon-profile-tests.json
```

These audit commands require matching private local inputs and fail if they are absent or changed. An ordinary firmware build needs only the reviewed header. Passing the audit does not replace compilation, payload inspection or capacity checks against the current layout.
