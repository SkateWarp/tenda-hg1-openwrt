# Verification storage under WSL

Temporary source reconstructions can consume Windows capacity even when Linux reports ample virtual disk space. Deleting a directory frees Linux blocks but does not establish how many bytes Windows reclaimed from the distribution's virtual disk. The host workflow checks the actual Windows backing drive with [check_host_space.py](tools/check_host_space.py). The [local build guard](tools/guarded_build.py) repeats the mount and capacity checks every 20 seconds during compilation and stops its process group if the target escapes the verified cache or a reserve becomes unavailable. The qualified runs record measurements separately from filesystem trimming ranges.

Verification caches now have a separate ext4 image on E, mounted at `/home/anyelo/hg1-work-cache`. The selected filesystem preserves executable modes, relative links and Git/feed metadata while keeping its cache writes in the image on E. The current image was expanded online from 16 to 32 GiB. The active `build_dir`, including host tools and the cross-compiler build, is bound to a verified directory within that filesystem. Its architecture target retains a separate child bind mount. The WSL distribution, SDK and device backups keep their existing locations; this local storage work is separate from the deferred CI service.

The [cache utility](tools/wsl_cache.py) creates only a new image. It refuses to reformat an existing file, hide an occupied directory or overwrite a prepared checkout. It verifies the exact loop-device backing file before accepting a mount. Its `prepare` action establishes that mount before invoking the normal pinned-source preparer, with an 8 GiB reserve checked for the cache filesystem, C and the selected Windows backing drive. An absent mount is an error rather than a successful check of the distribution filesystem.

For a new installation, create a dedicated image on a Windows filesystem that supports sparse files. The default capacity is 16 GiB. Sparse marking precedes extension, and ext4 uses nondiscard and lazy initialization so that creation does not require zero-filling the entire logical file through Windows file sharing. The first local cache was allocated before sparse creation was added and subsequently expanded online; its current logical capacity is 32 GiB. The final sparse creation path was tested with a separate empty image that was then unmounted and removed.

```sh
python3 tools/wsl_cache.py create \
    --image /mnt/e/ONT/hg1-work-cache.ext4 \
    --mountpoint /home/anyelo/hg1-work-cache
```

On the current machine the image already exists. The following command mounts it if needed, verifies the backing file and prepares a new source checkout. Choose a new name for each independent reconstruction.

```sh
python3 tools/wsl_cache.py prepare \
    --image /mnt/e/ONT/hg1-work-cache.ext4 \
    --mountpoint /home/anyelo/hg1-work-cache \
    --name next-verification
```

Feed preparation still runs inside the resulting checkout, using its pinned feed lock. Verification then compares the recorded source inputs with the actual firmware build. Cache names and locations do not change the firmware source pin or patch set.

```sh
cd /home/anyelo/hg1-work-cache/next-verification
python3 tools/tenda-hg1/luci_feed.py
```

The mount is established by the utility when used. The image and its contents persist on E, while a later WSL restart can remove the live mount. Run `mount` or `prepare` through the utility before using the cache after a restart; no persistent mount-table entry is installed by this helper. `status` verifies the existing mount without changing it.

Keep QEMU workspaces below this verified ext4 mount as well. The control harness uses a Unix domain socket for its serial console, which direct Windows DrvFS paths on E do not support. An ext4 workspace retains the backing storage on E and supports that socket. Choose a short workspace name to stay within the harness's socket path limit; the prepared source checkout and VM workspace can be separate directories under the same mount.

```sh
python3 tools/wsl_cache.py status \
    --image /mnt/e/ONT/hg1-work-cache.ext4 \
    --mountpoint /home/anyelo/hg1-work-cache
```

Creating or mounting the image invokes Linux root through the explicitly named WSL distribution. Commands operate on the selected image and mountpoint. A formatting timeout is an uncertain operation: inspect the formatter process and filesystem state before deciding what happened, and do not restart formatting merely because an observation expired. The initial local attempt was checked for formatter absence and an invalid superblock before its newly created empty file was retired. The corrected setup, fresh source preparation, full build-input comparison and refusal controls are recorded with the optical-gate qualification.

Completed Linux reconstruction caches are archived to E and compared before removal. The cache utility does not delete SDK files, configuration backups or build dependencies. Other writes to the WSL distribution still require monitoring of C. Sparse images also depend on free capacity on their Windows backing drive; their virtual free space alone is insufficient evidence of host capacity.

OpenWrt removes and recreates its kernel build directory during normal preparation. The first guarded build after moving that directory detected that the symlink had been replaced and stopped the job. Its replacement uses the architecture directory as the parent bind mount, so removing a kernel subdirectory continues to write to E. The copy was compared by hashes, modes and symlink targets before its old C copy was removed. The [downstream retirement report](reports/downstream-retirement-20261116/README.md) records the refused arrangement, verified copy, online expansion and successful guarded build separately.

The later [host/toolchain relocation](reports/build-storage-20261116/README.md) extends that arrangement to the complete build root. It excludes the existing architecture mount from copying, verifies file contents, modes, owners, symlink targets and internal hardlinks, and checks that the original source remains unchanged. The original C copy is removed only after the active generated-tree inventory matches, the existing architecture child is mounted, and compiler and required-mount checks pass. This reduces future distribution-disk growth from host and cross-compiler rebuilds. `staging_dir`, source metadata and other distribution writes still require the C reserve; Linux block release alone is not reported as Windows capacity reclaimed.

After a WSL restart, first mount and verify the backing image, then restore the full build root followed by its architecture child. The example below applies to the already verified local cache. A new checkout can instead be prepared entirely within the verified cache using the earlier procedure. Set hg1_tree to the matching prepared source tree and select a new report directory for each run.

```sh
hg1_tree=/path/to/the/prepared/openwrt
python3 tools/wsl_cache.py mount \
    --image /mnt/e/ONT/hg1-work-cache.ext4 \
    --mountpoint /home/anyelo/hg1-work-cache
sudo mount --bind /home/anyelo/hg1-work-cache/hg1-build-root-20261116 \
    "$hg1_tree/build_dir"
sudo mount --bind /home/anyelo/hg1-work-cache/hg1-target-build-20261116 \
    "$hg1_tree/build_dir/target-mips_mips32_musl"
python3 tools/guarded_build.py \
    --source "$hg1_tree" \
    --target-dir "$hg1_tree/build_dir/target-mips_mips32_musl" \
    --cache-image /mnt/e/ONT/hg1-work-cache.ext4 \
    --cache-mount /home/anyelo/hg1-work-cache \
    --source-host-drive C \
    --require-build-root-cache \
    --report-dir /mnt/e/ONT/next-local-build \
    --jobs 8
```

The guard requires the architecture target directory to be a real mount of the same verified loop filesystem, and checks both the Linux cache capacity and the actual Windows C/E capacity. `--require-build-root-cache` additionally checks the parent `build_dir` mount on every pass. Use that option for this relocated local tree; an architecture-only mount cannot satisfy it. Its minimum is 8 GiB. An absent required mount is refused before a build starts. The guard and source tools are host utilities and are not installed on the ONT.
