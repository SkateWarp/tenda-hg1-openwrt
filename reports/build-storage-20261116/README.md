# Complete build-root storage relocation

The active OpenWrt build root now resides on the verified E-backed ext4 cache. The preceding architecture-only arrangement kept kernel and target package writes on E, but left host tools and cross-compiler builds in the WSL distribution backed by C. Moving the complete `build_dir` keeps those generated writes on E as well. The existing architecture cache remains a separate child bind mount and was excluded from the copy. Source metadata, staging files and other distribution writes still require monitoring of C.

The copied inventory contains 339,308 entries, including 315,121 regular files and 4,921,215,471 logical file bytes. The comparison covers file hashes, modes, owners, symlink targets and internal hardlink groups. The source inventory matched again after copying, then immediately before switching. The active mounted copy matched the same inventory before the old generated C copy was removed. No source project, member SDK, device backup or credential store was deleted. The retained inventories are private host records; this report publishes their aggregate hash and results.

| OpenWrt location | Directory within the existing cache |
| --- | --- |
| `build_dir` | `hg1-build-root-20261116` |
| `build_dir/target-mips_mips32_musl` | `hg1-target-build-20261116` |

Both mounts were checked against the same loop device and its exact backing image. The [host storage instructions](../../HOST-STORAGE.md) restore the parent before its architecture child after a WSL restart. No distribution shutdown or persistent mount-table change was used. These mounts do not make the whole WSL distribution E-backed.

The build guard adds `--require-build-root-cache`. Its shared check routine verifies the parent mount as well as the required architecture mount on every pass. Before relocation, the real architecture-only setup was refused with this option and no build started. After relocation, the same check accepted both mounts and the actual Windows and cache reserves. These were check-only controls; no new firmware build or new build-bound monitoring run is claimed. The existing build loop continues invoking the shared check every twenty seconds and retains its eight-GiB minimum reserve.

The staged cross-compiler produced an ELF32 big-endian MIPS object after activation. The compiler executable and `cc1` in the relocated final GCC build tree also produced MIPS assembly. The completed firmware's normal recheck passed bank structure and fit, effective board/kernel configuration, rootfs contents, upgrade packaging and installation instructions. Its recorded source inventory and artifact hashes still matched the successful build. No production source or firmware image changed, so QEMU and optical tests were not repeated for this host-only change.

Removing the generated tree released Linux filesystem blocks. A subsequent root trim completed and reported 13.8 GiB of discarded ranges. Windows C nevertheless reported exactly 9,343,152,128 bytes available both immediately before and after that trim. This report claims no Windows capacity increase from the trim. The backing-drive reserve remains an independent requirement rather than being inferred from Linux virtual free space or discard totals. A separate read-only Windows cache scan made no file changes.

The HG1 was not accessed during this work. The completed-receive firmware delivery and its previous qualification remain unchanged. The user identity-edit notification, physical candidate update, electrical recovery and live OLT service tests remain pending.
