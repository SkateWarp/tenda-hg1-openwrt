# HG1 stock boot contract: offline evidence

This review concerns archived files and the OpenWrt source. It does not identify
the currently installed loader, validate physical RAM ownership, restore stock,
change an environment, access an ONT or establish a successful hardware boot.
The audit concerns offline evidence and bank-size verification.

## Evidence and accepted kernel format

The original 256 KiB `mtd0.bin` in the local capture
`/home/anyelo/ont-httpd/artifacts/bootloader/rtl9602c-live-20260725` has SHA-256
`8c8aacb9c49a4e98cfbc2ec587455743611ee3ee561d9780b0eda0653aea4e85`.
Its second stage is a legacy uImage at offset `0x16050`, with a 69,760-byte LZMA
payload. The decoded 183,404-byte program contains the version string
`U-Boot 2011.12.NA-svn198 (May 28 2021 - 17:01:35)` and has SHA-256
`5e71e8219cec7a1d837b09467b30db4f747d901137d6e819a6ba2bef54dc435a`.
This identification comes from the captured bytes, not an assumption that
every Realtek loader implements upstream U-Boot behavior.

The archived `mtd4.bin` and `mtd6.bin` are identical, begin directly with legacy
uImage magic `0x27051956`, and contain a 1,283,030-byte image followed by partition
padding. Its SHA-256 is
`5d61f386d14ac8450e6169e9dd6d51bf360b7d44f8d3a627e0c3c940ad00de46`.
The stock bank image uses Linux OS ID 5, MIPS architecture 5, kernel type 2,
LZMA compression 3, and load/entry `0x80000000`. Header and payload CRC32 are
valid. These are the format fields already checked by this port's
`check_image.py`.

The exact loader's `bootm` accepts a legacy uImage. Its captured command path
does not parse FIT or a separate device tree. The appended DT is interpreted
by this kernel, which enables `MIPS_RAW_APPENDED_DTB`. Realtek VMIMG and TAR
headers belong to firmware updater commands; they are not required around a
kernel passed to this `bootm`. The updater commands can write both banks and
save the environment, so they are outside this validation workflow.

The archived stock A/B layout was as follows; it is not the current v2 layout:

Stock `k0` starts at `0x076000` and `k1` at `0x43b000`, each with capacity `0x140000`. Rootfs banks `r0` and `r1` begin at `0x1b6000` and `0x57b000`, each with capacity `0x285000`, using `root=31:5` and `root=31:7` respectively. The early port retained eight MTD indices and reserved the final `0x1000` of each rootfs bank for a historical signed record; this was a conservative port check, not a stock `bootm` requirement.

The current [single-image layout](OPTICS-PERSISTENCE.md) has seven partitions and different payload capacities. It retains the same bootloader and factory-region offsets. Use the generated installation instructions for the current artifact rather than the historical bank values here.

## Handoff defect corrected in this port

The captured B1 Linux handoff reserves `argv[0] = NULL` and supplies an argument
count which includes it. The previous `prom_init_cmdline()` converted every
pointer through `CKSEG1ADDR` before checking NULL. Consequently, a NULL entry
became `0xa0000000` and kernel bytes could be read as a command-line argument.

The source correction checks the raw table pointer/alignment and count first,
skips raw NULL entries before conversion, and bounds source reads by remaining
command-line capacity. A valid `argv[0]` remains supported, as do physical,
KSEG0 and KSEG1 aliases. The count is capped at the captured loader's
`0x400 / 4 = 256` table entries. Arbitrary nonzero pointers are not certified as
owned RAM by these checks.

`python3 tools/tenda-hg1/test_prom_cmdline.py` compiles the actual parser on the
host with UBSan and checks 18 synthetic cases, including stock bank selection,
NULLs, malformed table/count, empty strings, prior arguments and bounded copy
against an inaccessible guard page. The isolated MIPS object decreased from
672 to 588 text bytes using the existing Kbuild compiler flags. See
`reports/prom-cmdline-review.json`; compressed bank size must still be measured
after the complete rebuild.

## RAM testing remains unqualified

An earlier candidate, SHA-256
`b9a2433ce9c1717de8d0d1951fa483a9cd98f6e7306821b0bdc5530fc82eb7df`, was
1,307,011 bytes and decoded to 4,407,867 bytes at `0x80000000`, ending at
`0x8043423b`. Loading that compressed image at `0x80400000` would overlap its
decompression destination. These measurements identify that specific earlier
candidate, not the eventual rebuilt artifact. No replacement RAM address is
certified by this audit.

The stock loader resides at `0x81c00000`; its argument/environment tables are
placed near `0xa1f00000` on a 32 MiB unit. A future RAM test needs an explicit
source interval which excludes the kernel's full ELF memory extent (including
BSS), appended DT, loader/heap/stack, argument tables, network DMA and LZMA
workspace. Simple compressed-size fit or a non-overlap with only the decoded
file is insufficient. The loader's overlap check occurs after decompression,
and its LZMA wrapper has weaker length checks than the offline decoder.

In this captured loader, `autostart=no` does not make an explicit Linux `bootm`
load-only. Some normal boot-selection scripts call `saveenv` and arm a
watchdog. The archived network download default address is also affected by
startup and environment state. None of these paths should be treated as an
implicitly harmless test command.

The archived K26/V26 Linux syscall table routes standard MIPS o32
`kexec_load` (4311) to the unimplemented handler, returning `-89` (`ENOSYS`).
The local `check_stock_kexec.py` audit reproduced that result. An SSH session
and an ordinary `kexec` binary therefore do not establish a stock RAM-boot path.

## Existing offline tools and their limits

The contract sources are local files in `/home/anyelo/zrvboot-repo/docs/independent`:
`BOOTM_CONTRACT.md`, `HANDOFF_CONTRACT.md`, `NETWORK_CONTRACT.md` and
`UPDATE_CONTRACT.md`. They identify the captured instruction spans and explain
where this vendor loader differs from generic U-Boot expectations.

`zrvboot-repo/tools/audit_rtl9602c_stock.py` checked the capture's pinned hashes, headers, CRCs, LZMA and extracted-loader equality and passed for the archive above. This port's build, image, rootfs and board checkers establish provenance, payload fit, bounded decoding, appended-DT identity, packaged modules and geometry; their PASS does not establish physical boot or GPON registration.

The independent `check_stock_kexec.py` verified the archived syscall table and exact unimplemented return. That project's `kernel_layout.py` inspects ELF load extents, but its own `0x80040000` layout differs from this port and cannot be applied unchanged. Its ISA, probe and RLX tests provide static or modeled evidence, not silicon proof. Its QEMU smoke environment likewise does not model HG1 peripherals. The passive serial-capture helper was not used on hardware in this audit.

Recovery remains a separate future scope. Historical documentation reports a
preloader XMODEM path that erased code while executing from NOR; it must not be
assumed to be a recovery mechanism. Existing stock-restoration tools have
specific original/installed hashes and hardware-state preconditions. None was
run, and no physical restoration or loader replacement is authorized by this
offline audit.
