# Original optical driver observation

The original optical driver initialized successfully under the HG1's original Linux 2.6.30.9 kernel. An instrumented private copy returned zero after 1,512 observed SDK calls. Twenty selected GPIO and I2C observations were retained, with none dropped. GPIO0 changed from low to high across the original read of RTL8290B register `0x385`, as it did in the modern diagnostic. The original driver also configured GPIO29 and its interrupt before these event operations. [The physical result](physical-result.json) and [selected trace](selected-trace.json) record this outcome.

The generic V26 kernel matched the kernel in the installed bank byte for byte. Its compressed image was loaded into RAM by original U-Boot, with the source, decoded kernel, BSS and loader workspace checked for overlap. The installed rootfs was mounted read-only and normal vendor initialization was bypassed with `init=/bin/sh`. All fourteen MTD partitions were verified read-only before loading the driver. The bootloader environment changes were volatile. The kernel command-line construction lost the final zero of `panic=0`; the effective panic value was checked as zero and the read-only and alternate-init arguments survived. [The layout review](layout-review.json) retains the preparation-time checks.

The installed rootfs is not an untouched generic vendor image. Independent extraction found that its optical module differed from the generic V26 module in one logging-priority byte. All 371 executable sections matched. The experiment used the generic module whose hash is in [the observer build record](observer-build.json). This distinction prevents an installed local modification from being mistaken for original vendor behavior.

Instrumentation redirected six imported SDK functions through small wrappers: I2C read and write, GPIO data, direction, selection and interrupt setup. Each wrapper called the original SDK operation with its original arguments and returned its result. GPIO data, direction and the two banks' GPIO selection registers were sampled around selected operations. Results were buffered in RAM and printed after the original initializer returned. The original executable-section bytes, module metadata and original data remained unchanged; the initializer relocation called the wrapper, which called the original initializer once. No new unresolved symbol or device write was introduced. The MIPS-I observer was checked for instructions unsupported by this CPU.

The original trace incorrectly labels its fourth register `mode`. That sample comes from uncached address `0xbb00004c`, the GPIO function-selection word for bank 1. The actual RTL9602C `IO_MODE_EN` register is at `0xbb023018`, which this observer did not capture. The modern diagnostic's `mode` field does read that latter register, so those two fields cannot be compared. [The register correction](register-correction.json) records the addresses and checks against the same V26 kernel metadata and instructions. Raw trace rows are retained unchanged. The GPIO0 transition is derived from `data` at `0xb800330c`, and is unaffected by this labeling error.

This is a narrowly scoped initialization observation, not a production tracing facility. Its buffer and counters are not synchronized for general concurrent use. Extra reads and wrapper overhead also affect timing. The experiment neither establishes timing equivalence nor observes every operation inside the SDK. No vendor module or instrumented binary is distributed with the OpenWrt image.

The same unit's current `rtl8290b.data` was reconstructed from the fresh configuration backup using the checked JFFS2 reader. Its full 4,096 bytes matched the earlier stock backup, and the prefix consumed by the modern driver matched as well. The file was staged under a read-only RAM mount at the path the original module reads. The temporary read-only factory mount was removed before driver loading. This preserves the surviving calibration; it does not establish that the file was measured during manufacture. Calibration bytes, credentials, identity and raw vendor logs are excluded from this report.

The following observations use register numbers in the modern driver's flattened notation; the trace records their SDK slave and register arguments separately.

| Observation | Original driver | Modern diagnostic |
|---|---|---|
| GPIO0 before reading `0x385` | Low | Low |
| GPIO0 after reading `0x385` | High | High |
| Value returned by `0x384` | `0x30` | `0xb1` |
| Value returned by `0x385` | `0xa0` | `0xa0` |
| TX_DISABLE during these operations | Low | High |
| GPIO29 interrupt configuration | Present | Events polled |
| Initialization result | Module returned zero | Activation stopped with `-5` |

The shared transition rules out treating it as behavior unique to the modern driver. Its occurrence with the stock GPIO29 setup also rules out the absence of that setup as the sole explanation. It does not prove the I2C read caused the change, that GPIO0 represents the physical signal assumed by the modern guard, or that the original optical path is healthy. GPIO register semantics, routing and board wiring remain to be established before changing that guard. The original driver and modern diagnostic used different TX_DISABLE levels and bank-0 GPIO selection masks; the original `IO_MODE_EN` value is unknown. Their electrical conditions were not established as equivalent.

[Preparation history](preparation-history.json) records the failed Ethernet transfer, limitations of the original BusyBox and serial transport corrections. The corrected decoder passed all 256 byte values before the complete module transfer; device readback then matched the intended module. QEMU user-mode failures in the original `awk` and `diag` are recorded as emulator observations, separate from the successful physical module load.

After the experiment, the unit returned to Linux 6.18.63 and the unchanged production userspace in RAM. [Return validation](return-modern.json) checks all 17 preserved configuration and access files, SSH, the HTTPS login form and package versions. SHA-256 readback of the bootloader, both environment partitions and factory configuration matched the fresh pre-experiment backup. Optical startup remains disabled with a fresh unattempted state, all inhibition flags asserted and NOR write support compiled out. No second optical attempt was made after returning. There was no connected fibre; successful module initialization does not qualify optical output, O5, OMCI or service traffic.
