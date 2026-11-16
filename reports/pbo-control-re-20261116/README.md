# Original downstream controls and optical polarity

This investigation narrows two questions raised by optical recovery and downstream SID reuse. The original PBO initializer does not provide an explicit acknowledgement that every downstream producer has stopped. A separate original optical-polarity API selects a register that does not own the requested field and returns an error before register I/O in the instruction replay. Neither result establishes an electrical fault or qualifies a physical reset sequence. The production firmware and its source manifest are unchanged by this report.

The original uncompressed kernel has SHA-256 `0a6653e78b44c12aa42c1e050b2444f390b8d1d9adeda81a576d2421f23e011d` and loads at `0x80000000`. Ghidra 12.2 exported bounded instruction windows from that image. All 144 control words, 68 polarity words and 608 words in the complete PBO windows matched the original bytes, with no undecoded instructions. These are bounded static windows; they do not establish that every caller or indirect register writer in the image has been identified.

The member SDK PBO source is byte-identical to the related GP3000 reference at commit `5090fbcb6ba743dd7b1314811ef557bad0460147`. The comparison is recorded by hash without including either source file. The selected member and related GPON sources have 170 common functions; normalized function bodies differ in `dal_rtl9602c_gpon_forcePRBS_set`, and the related tree has three additional receive-PRBS functions. This comparison does not cover macro expansion or all global data. The selected PON MAC sources also differ in the optical-polarity accessors. Access to these files does not grant permission to redistribute them. No member SDK source, header, binary or document was uploaded to the model or added to this repository.

## What the original controls establish

The original downstream state setter at `0x8014e560` performs one read-modify-write of bit 0 at register offset `0xf0a0ac`. Its getter at `0x8014ec34` reads that bit. The initialization getter at `0x8014eb94` reads bit 0 at `0xf0a0c0`. The full PBO configuration routine at `0x8014f5e0` and memory routine at `0x8014f354` disable buffers, program geometry and enable them again. The reviewed scope contains no explicit downstream occupancy or producer-drain acknowledgement between these operations. The code cannot tell us whether disabling the buffer has an implicit flush effect inside the ASIC.

The field table also names downstream clear-data-back, clear-block-count and reset fields. Those names alone do not specify ordering, pulse semantics, completion or effects on other DMA masters. They are not sufficient evidence for a new recovery sequence. The community driver's root-only pipeline observation remains diagnostic: global queue and occupancy samples do not certify that a particular internal SID can be reused safely. The completed-descriptor mitigation in the preceding candidate still excludes only frames already completed when its scan runs. A frame completing later and residual ASIC traffic remain physical qualification items.

## The polarity lookup discrepancy

The original register descriptor table places field 743 at bit 2 of selector 264, offset `0x22090`, corresponding to `WSDS_DIG_18`. Selector 258, offset `0x22078`, corresponds to `WSDS_DIG_12` and contains a different full-width field. The original polarity setter at `0x80138adc` and getter at `0x80138c4c` both pass selector 258 with field 743. The selected member SDK repeats that pair, while the related source uses selector 264.

Executing those original functions and their original field-lookup helpers returns 7 for valid initialized calls, before modeled register I/O. A separate synthetic caller using selector 264 succeeds through the same original HAL helpers and accesses bit 2 at `0x22090`. That is a positive control of the lookup and bit mapping. It does not show that the original accessor runs during normal boot, identify the physical BEN polarity, or explain GPIO0 behavior. The community driver already accesses the DIG18 register directly; it does not call this original accessor. The GTC upstream burst-polarity control is a separate field and was not substituted for BEN polarity.

## Reproducing the software result

`replay_stock_controls.py` uses the existing reference interpreter from the separate RTL9602C kernel research tree. Its lock checks the full original image, instruction spans and HAL data before executing instructions. The wrapper temporarily selects bounded original entry points, restores the interpreter's dispatch metadata afterwards and leaves all original instruction bytes unchanged. Physical register access and injected transport failures are modeled boundaries. The script is an optional research tool, with no dependency added to firmware compilation.

```sh
python3 -s reports/pbo-control-re-20261116/replay_stock_controls.py \
    --reference-root /path/to/rtl9602c-linux \
    --output /path/to/new-stock-control-replay.json
```

The result contains 137 passing cases. They cover both downstream states, preservation of neighboring bits, invalid arguments, initialization and pointer guards, register-transfer failures, the original polarity lookup error and direct HAL positive controls. The original scalar helper maps the injected `-5`, `-110` and `-121` transport errors to its generic `-1`; the report does not claim those original APIs preserve the incoming errno. The companion summary records hashes of the reference interpreter and lock, original spans, grouped returns and I/O event counts. Raw original firmware and member source are retained privately.

Two OpenCode GLM 5.3 reviews completed with reasoning effort `max` and an effective output budget of 131072 tokens. The accepted conclusion is limited to the examined explicit software paths. Claims that the absence of a poll excludes an implicit hardware flush, that a small instruction sequence has a measured duration, or that the examined windows exclude every alternative writer were rejected. Existing recovery fault-injection results are documented in `overlay/tools/tenda-hg1/OPTICAL-RECOVERY.md`; this investigation does not replace their pending electrical and live OLT tests.

## Read-only device baseline and metadata correction

Authenticated SSH used a pre-existing matching host key. Cached runtime metadata showed Linux 6.18.63, a JFFS2 user overlay and saved optical startup disabled. The filtered retained log contained no GPIO0, I2C timeout or optical recovery fault match. With optics disabled, that observation says nothing about optical stability. The loader, both environment partitions and factory configuration partition retained read-only MTD flags. This investigation issued no configuration or flash write, reboot, optical command or diagnostic register experiment.

A read of the NOR kernel partition identified a valid 1423321-byte uImage with SHA-256 `33f899aa5773ec355ffab664165fe4e1dad97d7b48917a4c0511eb20faffacc2`, matching the preceding physical installation record. The hash `b08153d04a480f10dc94a928ab28ce0e250cb73767515018f16f36179f7c6afe` identifies that installation's sysupgrade image. The preceding downstream-retirement summary incorrectly labeled it as a kernel hash; the corrected summary now records both artifacts separately. The original signed delivery is preserved, and a revised delivery carries this metadata correction with identical candidate firmware bytes.

The kernel's runtime notes contained only zeros, so no usable running build ID was available. Reading the stored NOR image identifies that image; it does not attest every executing kernel byte. The newer completed-receive candidate remains uninstalled, and the user's saved-identity notification remains pending. No new firmware build or QEMU run is needed for these documentation and evidence changes. The build cache remains on its verified E-backed filesystem, with the existing free-space guard required for subsequent builds.
