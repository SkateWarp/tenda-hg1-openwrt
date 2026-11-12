# HG1 calibration port and historical replay audit

This document records the earlier offline calibration adaptation. Its memory-only replay and permanent-hold qualification results are retained as provenance. The current kernel-owned hardware integration is described in [Optics and persistence](OPTICS-PERSISTENCE.md); the limitations below should not be mistaken for missing current code or for successful hardware qualification.

The adaptation uses the reviewed V26 RTL8290B contract and accepts the verified historical unit parameter file. File validation, digital GPON staging and optical register execution are separate operations. In the original replay milestone, transmission remained held and the bus existed only in private process memory.

## Parameter and arithmetic contract

`hg1_optics.c` is a portable library without I/O. It validates consumed fields before publishing a plan, accepts files of at least 1,566 bytes and does not interpret trailing data. It requires the reviewed 133-byte A4 region. Initial iteration emits 256 A0 registers, 128 A2 registers and 133 A4 registers; the A4 length byte is not programmed as a register.

APC follows the branch selected by the file: thermal LUT pairs or initial 12-bit codes. In LUT mode, the loop setting determines whether both codes, only bias, only modulation or neither are updated. Fields unused by that branch are not reinterpreted as initial currents.

FSU uses its own target and thermal reference together with measured currents and temperature; it does not replace initial APC. Zero fields retain the documented stock defaults 50000 and 333 and expose `fsu_stock_defaults_required`. Those algorithm constants are not another unit's calibration and do not authorize transmission. Both portable arithmetic and executable sequencing reject overflow before requesting a DAC update. The sequence uses a 64-bit temporary for `target + (temperature - reference) * step` and returns ERANGE if the result exceeds 32 bits. This intentionally rejects corrupt inputs that stock would wrap while retaining valid-input rounding. Regression cases include one valid saturation and two synthetic overflows.

Temperature uses fourteen nine-bit samples, clamps each to 233..383 and discards the two highest and two lowest. DDM output is signed Q8 and includes a subsequently acquired fraction. VCC is expressed in 100 microvolt units, bias in 2 microampere units and TX/RX power in 0.1 microwatt units. Calculations preserve the reviewed rounding order and word operations. Zero divisors and invalid acquisitions return errors rather than fabricated measurements.

## Sequence and replay

`hg1_optics_backend.c` and `hg1_optics_sequence.c` implement cold startup, post-cold work, FSU and a DDM cycle through explicit read, write, delay, clock and inhibit callbacks. State creation copies the parameter file, preventing concurrent reload. Operations retain the first error and stop the attempt; they do not restore registers, retry failed writes or release inhibition. Polls have both clock deadlines and iteration bounds. Stock ticks are interpreted with HZ=100.

The original milestone did not supply physical callbacks, power/pin ownership, a GPIO interrupt handler or periodic supervision. Those missing owners were an explicit reason to keep replay isolated. The later kernel owner adds transport and supervision, but the actual electrical inhibit and optical output still require physical qualification.

`hg1_optics_replay.c` exposes `hg1_optics_cold_replay()` through the explicit `rtk_factory hg1_optics_replay` verb. It accepts no external callbacks and accesses no devices. It simulates identity, state and ADC values, returning only status, errors and counts. Normal boot does not invoke replay. Its C member `ddm_valid` means one simulated cycle completed, presented in JSON as `ddm_cycle_completed`. That initial phase covers TX/RX/bias/temperature; VCC requires a later phase. Neither it nor `cold_configured` describes a physical measurement when returned by replay.

## Reproducing the historical evidence

```sh
python3 tools/tenda-hg1/test_hg1_optics.py \
  --re-source /path/to/rtl9602c-linux --factory-backup /path/to/archived-config.bin
python3 tools/tenda-hg1/test_hg1_optics_backend.py \
  --re-source /path/to/rtl9602c-linux --factory-backup /path/to/archived-config.bin
python3 tools/tenda-hg1/compare_optics_versions.py \
  --re-source /path/to/rtl9602c-linux \
  --rootfs-2021 /path/to/rootfs2021 --rootfs-2022 /path/to/rootfs2022 \
  --rootfs-2026 /path/to/rootfs2026
```

The calibration reports exclude identity, credentials and parameter values. The port tests compare APC, temperature, FSU and RX against the independent native reference using synthetic data and the verified historical file. Backend tests run ASan/UBSan and inject failures into every sequence operation, including writes that alter the simulated bus before returning an error. They also reject truncated files, wrong identity and expired polls.

The version report checks 166 pinned V26 sections. The 2021 and 2022 modules are identical to one another. They share the studied A0/A2/A4 loaders, DAC setters, temperature and RX routines with V26, but differ in APC, user parameters, cold init4, FSU and TXPower2. Adopting V26 therefore does not claim behavioral parity across versions. All three CLIs contain the A4 table and count, which alone does not verify every older call site.

`calibration-sequence-source.json` records native source provenance and adaptations. No vendor module or per-unit parameters are distributed. `calibration-mips-size.json` records 27,008 raw section bytes across four MIPS objects before linking and compression; only the final `bank-fit.json` establishes complete image sizes.

## Inhibit and lifecycle findings

All three `insert_europa.sh` scripts specify I2C bus 1, IRQ GPIO 29, TXDIS GPIO 13 and TX power GPIO 0. Those values identify stock wiring, not electrical polarity or proof that a GPIO state silences transmission.

`hg1_seq_cold_init()` requests reset at `0x399`, loads A0/A2/A4 and sets bit 4 at `0x27b`, whose inverted logic disables the TXDIS input. Later RX initialization changes `0x3c1` and `0x254` according to byte 1460 and TXDIS enable according to byte 1477. Holding GPIO 13 high before cold startup therefore does not establish continuous inhibition throughout reset and configuration. Silently changing these writes would also cease to reproduce stock behavior.

`audit_hg1_inhibit.py` wraps the real backend callbacks with a memory bus and synthetic parameters. It demonstrates TXDIS-disabling writes after a successful inhibit callback. Its report contains counts, script wiring and public-script hashes; PASS means the audit reproduced the concern, not that physical inhibition passed. It can be rerun with the same three `--rootfs-2021`, `--rootfs-2022` and `--rootfs-2026` inputs used above.

The owner must serialize Luna SWCORE optical transport against readers, diagnostics and workers, check full identity `82:90` and variant `01`, bound every transaction and the session, and retain a physically effective inhibit throughout startup. TXPWR readback, closing a descriptor or terminating a process does not prove such a barrier. The historical kernel did not enable the generic I2C subsystem, so simply attaching a generic userspace I2C tool was not an integration path.

The independent lifecycle audit identifies FSU cadence from byte 1508 with HZ=100, immediate DDMI followed by 300-tick intervals, and a policy-dependent bandwidth worker every 500 ticks. It also identifies GPIO 29 interrupt masks/readouts at `0x259`, `0x25a`, `0x381`, `0x384` and `0x385`, and PLOAM event-20 notification. The SDK's falling-edge setting does not map a GPIO number directly to a Linux IRQ. The current port uses a serialized kernel worker and polling because no native GPIO interrupt domain is implemented. O5 or factory identity alone never establishes electrical or optical safety.
