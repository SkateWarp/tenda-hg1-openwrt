# HG1 optical calibration compatibility

This is a historical offline audit of the hold-only qualification milestone. The current kernel owner and activation sequence are described in [Optics and persistence](OPTICS-PERSISTENCE.md). Statements below about pending integration and unavailable activation describe that earlier milestone, whose reports remain preserved; physical qualification is still outstanding.

The HG1 profile keeps GPON activation disabled while admitting validated
optical planning and guarded digital identity staging. It is an
integration/build artifact, not a qualified optical firmware. The existing
factory calibration remains unchanged. No calibration file or unit identity
is embedded in the image or this report. A valid plan or staged identity does
not mean optical settings were applied.

## What the archived inputs establish

[The baseline optics audit](reports/optics-audit.json) was produced with the three extracted Tenda
root filesystems, the historical configuration backup, and the pinned
reverse-engineering evidence in the separate `rtl9602c-linux` project.
It records the inherited parser's limitation before the portable HG1 adapter;
it is not a report of optical activation by the new adapter.

The 2021 and 2022 `europa_drv.ko` binaries are identical. The 2026 binary
differs, including its APC/FSU and user-parameter routines. The 2026
startup sections match the reverse-engineering evidence lock.

The historical JFFS2 partition reconstructs a 4096-byte `rtl8290b.data`.
The pinned partition/file identity, active directory entry, inode and
compressed-data CRCs are checked. This proves archived-file provenance;
it does not establish the current calibration of an attached device.

A host compilation of this checkout's `rtk_factory` reads identity and
authentication fields successfully. Output is captured and discarded.
`optical_cal` emits coefficients, without establishing physical correctness.

The inherited `laser_cal` command fails because both assumed current words produce DAC codes
below its minimum of 16. Neither word exceeds its 50000 threshold.
The parser failure is retained; the range is not relaxed.

The stock startup contract explains why interpreting this failure as corrupt
calibration would be wrong. APC initialization selects either a temperature
lookup table at file offset 1024 or explicit 12-bit codes at 1420–1423,
depending on file byte 1501. The archived HG1 file selects the explicit-code
branch. The word at 1546 (`0x60a`) is used as an FSU target in internal mode 0;
the equivalent target in modes 1 and 2 is at 1554. Stock adjusts this target
using runtime temperature and current state before DAC programming. It is not
a replacement for the initial APC code.

The inherited `laser_cal` interprets words 1542/1546 directly as initial currents
and converts them with `uA * 4096 / 50000`. Adapting only those offsets, units
or thresholds would omit the stock startup/control behavior. This audit does
not introduce such a shortcut, a default calibration, or another unit's codes.

Evidence is described in the separate project's `docs/rtl8290b.md`, sections
“APC configuration and offset calibration” and “FSU completion and the current
workaround”; the corresponding implementation is
`src/drivers/mfd/rtl8290b-startup.c`. The audit verifies the original 2026 ELF
sections against `config/rtl8290b-startup-lock.json` and verifies extraction
against `config/rtl8290b-parameters-lock.json`. It does not execute those
vendor routines.

The [three-dump GPON comparison](reports/gpon-dump-comparison.json) additionally
shows that identical identity scripts do not imply identical OMCI binaries or
cold kernel initialization. The V26 userspace selects among RTL8290B,
GN25L95 and UX3320. The portable adapter below implements the reviewed
RTL8290B contract; it does not claim support for those other optical families.
The evidence matrix and receiver recipe are described in
[GPON-PROFILE.md](GPON-PROFILE.md).

[The optical version comparison](reports/calibration-version-evidence.json)
checks 166 locked V26 sections and compares selected routines in all three
archives. The 2021/2022 module and CLI binaries match each other. Their
A0/A2/A4 loaders, 12-bit DAC setters, temperature routines and RXPower code
match the selected V26 sections; APC initialization, user parameters, init4,
FSU completion and TXPower2 differ, and the V26 `tx_mod_bias_set` section is
absent under that name in the older modules. The A4 table appears once in all
three CLI files, which does not prove identical callers. The implemented
runtime contract is explicitly the reviewed V26 RTL8290B behavior; no complete
release parity is claimed.

## Portable calibration adapter

The HG1-specific `hg1_optics.c` implements bounded parsing and pure calculations
for initial register mapping, temperature sampling, APC, APD, FSU and DDM.
It performs no bus operation, GPIO change, clock/reset control or transmission
activation. It keeps the stock distinction between an initial DAC code and
an FSU target. A plan can report the stock algorithm's default constants when
the corresponding target/reference is zero; those algorithm constants are
not calibration borrowed from another unit and cannot authorize transmission.

[The portable calibration tests](reports/calibration-port-tests.json) compare
the implementation with the audited native reference using synthetic data
and the verified historical file. They check truncation and invalid extents,
register mapping, explicit-code/LUT APC branches, temperature trimming, FSU
rounding and receive calibration. The archived file now passes the separate
HG1 parser and its APC comparison without changing `laser_cal` thresholds.
The report still records `hardware_qualified=false`.

`rtk_factory hg1_optics_plan` publishes a bounded plan summary for the
provisioner. The plan and status are stored in volatile `/var/run` files with
private permissions. Public status exposes fixed enums and booleans, not unit
identity or calibration values. `plan_valid` means the input passed the HG1
parser; it does not prove the detected optical chip, electrical state or
successful application of a register plan.

The cold-start backend in `hg1_optics_backend.c` and
`hg1_optics_sequence.c` adapts the audited startup, post-startup, FSU and DDM
paths to callbacks. `hg1_optics_replay.c` supplies only a private memory bus
with synthetic chip status and ADC inputs. It has no physical bus implementation.
[The backend report](reports/calibration-backend-tests.json) records successful
host tests under ASan/UBSan, including 3848 injected I/O/delay/inhibit failures,
1566 short inputs, bounded timeout, rejected chip identity and no replay after
a latched failure. It also verifies startup, post-startup, FSU and one initial
DDM cycle using the historical unit file in the simulator. `ddm_valid` in that
report, and `ddm_cycle_completed` in the command's JSON, mean a simulated cycle
covering TX, RX, bias and temperature; VCC requires the following phase. These
are not physical telemetry readings or proof of complete DDM operation.

Integration with the real HG1
owner of I2C, GPIO, clocks, reset and sampling remains pending. Simulated
sequencing, including failure handling, cannot establish that physical
startup has run or that optical power is correct. The firmware keeps its
physical optical path inhibited throughout the current preparation contract.
The adapted native source uses GPL-2.0-only, as declared by its package.

## Guarded identity preparation

The existing provisioning script ordinarily continues to serial programming
when `laser_cal` fails. A serial write is an activation trigger in the GPON
driver's generic path. HG1 instead selects `hg1_stage_identity()` before that
path. It validates the HG1 optical plan, requires factory identity and an
explicitly present PLOAM password, and checks `gpon_hold`, `laser_off`,
`skip_bosa`, `driver_ready` and `hg1_rx_profile_staged` before staging.
An empty password can be an explicit factory value; a missing value does not
fall back to another board's default. The receiver recipe must pass reset,
CAM cleanup and masked readback checks before its staged flag is published.

Password and OMCI identity fields are prepared in driver memory, then the
serial is written through the HG1-specific setter. This setter validates and
stores identity without invoking the activation path. The provisioner
requires `hg1_identity_staged` before reporting `digital_profile_staged=true`.
Failure reports the incomplete stage and preserves inhibition. It does not
claim that every identity field was committed atomically if a later write
fails. HG1 still skips the optional OMCI daemon reload and does not start an
activation retry worker. Factory identity acquisition for LAN setup remains
available.

The guard matches `tenda,hg1` exactly using `/tmp/sysinfo/board_name`, with
the device-tree compatible list as a fallback. Other board profiles retain
their existing behavior. The kernel boot arguments independently set
`luna_gpon.gpon_hold=1`, `luna_gpon.laser_off=1` and
`luna_gpon.skip_bosa=1`. The driver also enforces the HG1 board guard
independently of those arguments, suppresses optical polling and force-laser
behavior, and refuses activation for HG1. Reading identity is therefore
separate from permission to transmit.

## Reproduce offline

From the OpenWrt checkout, with the existing extracted archives available:

```sh
python3 tools/tenda-hg1/audit_optics.py \
  --re-source /path/to/rtl9602c-linux \
  --factory-backup /path/to/mtd3-config-before.bin \
  --rootfs-2021 '/path/to/FW tenda 2021' \
  --rootfs-2022 /path/to/2022-stock-rootfs \
  --rootfs-2026 /path/to/2026-stock-rootfs
python3 tools/tenda-hg1/test_optics_guard.py
python3 tools/tenda-hg1/test_hg1_provision.py
python3 tools/tenda-hg1/test_hg1_optics.py \
  --re-source /path/to/rtl9602c-linux \
  --factory-backup /path/to/mtd3-config-before.bin
python3 tools/tenda-hg1/test_hg1_optics_backend.py \
  --re-source /path/to/rtl9602c-linux \
  --factory-backup /path/to/mtd3-config-before.bin
python3 tools/tenda-hg1/compare_optics_versions.py \
  --re-source /path/to/rtl9602c-linux \
  --rootfs-2021 '/path/to/FW tenda 2021' \
  --rootfs-2022 /path/to/2022-stock-rootfs \
  --rootfs-2026 /path/to/2026-stock-rootfs
python3 tools/tenda-hg1/test_gpon_profile.py \
  --evidence-repo /path/to/rtl9602c-linux
sh -n package/utils/gpon-provision/files/gpon_provision.init
```

The audit requires Python 3, a host C compiler and zlib development headers.
Inputs must be bounded regular files. Its JSON intentionally suppresses unit
identifiers, authentication values, calibration values and raw parser errors.
A completed audit exits successfully even when `optical_activation_supported`
is false: that boolean records the port limitation, not an audit failure.

The guard tests use fake regular-file endpoints and synthetic identity data.
They verify HG1 selection, compatible-list fallback, reload behavior, absence
of an activation retry worker and unchanged provisioning on other boards.
The separate staging tests exercise the real HG1 provisioning function with
mocked factory reads and driver status, including missing prerequisites and
rejected writes. The calibration tests compare calculations, and
[the GPON receiver tests](reports/gpon-profile-tests.json) compare the recipe
against the hash-locked V26 instruction interpreter. None accesses an ONT.

Completing physical integration still requires reproducing the HG1 startup
and control contract with verified ownership, readiness and failure behavior,
then qualifying it against the specific unit and hardware. These software
checks alone do not establish optical activation support.
