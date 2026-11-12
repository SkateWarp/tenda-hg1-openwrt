# Kernel 6.18.63 adaptation

The HG1 profile builds the kernel archive with SHA-256
`81764a545072d160748beff4d9de2e7d95aa9f16e8261110288f067a2cc61d71`
over OpenXpon `17e9e8348e529798e09430a290796ec37ebb1290`.

Nine OpenWrt patches were removed after checking their resulting code in
6.18.63: PPP TX scatter/gather, PSE ENOENT sign, MHI IRQ rounding, r8152 XTAL
register, EIP93 register definition and algorithm registration ordering,
RTL8365MB mode mask, EIP93 HMAC algorithm selection, and the duplicate
8250 UPIO_AU case (upstream now preserves its already configured accessors). Their changes are
already present in this stable kernel; removing their duplicate applications
does not remove those fixes.

The remaining adaptations retain the OpenWrt behavior and the stable fixes:

- `610-netfilter_match_bypass_default_checks`: retain compat-copy truncation
  before counters while masking the internal flags in the userspace copy.
- `700-netfilter-nft_flow_offload-handle-netdevice-events-f`: unregister the
  notifier and retain the new `rcu_barrier()` at module exit.
- `737-02` phylink PCS: preserve `IS_ERR_OR_NULL()` checks for unavailable PCS.
- `737-09` MediaTek: preserve the upstream RT5350 MAC ops and restricted EEE
  modes while rebasing PCS discovery and the phylink creation move.
- `739-03` LynxI: carry upstream register-read error handling into the relocated
  state reader, before decoding registers or attempting link recovery.
- `795-05` MediaTek: omit the duplicate declaration of an existing loop index.
- `804` / `809-01` NVMEM: account for the now externally visible DT cell helper.
- `200-tools_portability`: define host compiler detection after the upstream
  tool overrides; preserve both the host and target warning gates.

The complete patch sequence is applied both to exported toolchain headers
and to the HG1 kernel. A successful HG1 compilation does not establish
runtime correctness or successful builds of the unrelated MediaTek/Airoha
platform drivers whose patches must also apply in this shared source tree.

The three complete generic source overlays were also rebased from 6.18.31
to 6.18.63, preserving only their intentional differences: MIPS KSEG0 module
allocation kmemleak accounting, ZTE PL011 register layouts, and NAND BBT
word-boundary masks. In particular, the module overlay must retain the newer
parameter cleanup API and the stable loader fixes. The build records all
three source hashes and compares their prepared copies after the module-strip
patch, so an old generic overlay cannot silently masquerade as a new kernel.
