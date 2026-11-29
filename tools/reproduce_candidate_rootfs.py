#!/usr/bin/env python3
"""Rebuild the HG1 candidate SquashFS from its signed base and offline APK feed."""
from argparse import ArgumentParser
from pathlib import Path
import gzip
import hashlib
import io
import json
import os
import subprocess
import tarfile
import tempfile

EPOCH = 1794485572
FULL_PACKAGES = ("gpon-provision", "kmod-hg1-gpon", "luci-app-hg1", "omci-mib",
                 "ont-mongoose", "pppoe-discovery", "tenda-hg1-gateway-services", "tenda-hg1-iptv")


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def finish_install(root):
    scripts = root / "lib/apk/db/scripts.tar.gz"
    remaining = io.BytesIO()
    with tarfile.open(scripts) as old, tarfile.open(fileobj=remaining, mode="w", format=tarfile.GNU_FORMAT) as new:
        for member in old:
            data = old.extractfile(member).read()
            if member.name.endswith(".post-install"):
                subprocess.run(["bash", "-s"], cwd=root, input=data, check=True,
                               env={**os.environ, "IPKG_INSTROOT": str(root)})
            else:
                new.addfile(member, io.BytesIO(data))
    with scripts.open("wb") as stream, gzip.GzipFile(filename="", mode="wb", fileobj=stream, mtime=0) as packed:
        packed.write(remaining.getvalue())


def reproduce(args):
    if os.geteuid() != 0:
        raise ValueError("Extract and compose as root to preserve SquashFS ownership and device nodes")
    layout = json.loads((args.candidate / "qualification/layout-and-input-signatures.json").read_text())
    manifest = json.loads((args.candidate / "qualification/composition.json").read_text())
    feed = json.loads((args.feed / "package-feed.json").read_text())
    trusted_feed = json.loads((args.candidate / "qualification/archived-feed.json").read_text())
    base_manifest = args.base / "BUILD-SHA256SUMS"
    if sha256(base_manifest) != layout["prior_signed_inputs"]["base"]["manifest_sha256"]:
        raise ValueError("Base manifest differs from the candidate's authenticated input")
    expected_hash = next(line.split()[0] for line in base_manifest.read_text().splitlines()
                         if line.split()[1] == "unsigned-rootfs.bin")
    rootfs = args.base / "unsigned-rootfs.bin"
    if sha256(rootfs) != expected_hash:
        raise ValueError("Base root filesystem checksum mismatch")
    key = args.feed / "keys/public-key.pem"
    if sha256(key) != feed["public_key"]["sha256"] or sha256(key) != trusted_feed["public_apk_key_sha256"]:
        raise ValueError("Feed public-key checksum mismatch")
    index = args.feed / "packages.adb"
    if sha256(index) != feed["index"]["sha256"]:
        raise ValueError("Feed index checksum mismatch")
    packages = sorted(args.feed.glob("*.apk"))
    if {path.name for path in packages} != set(feed["files"]):
        raise ValueError("Feed package inventory differs")
    for path in packages:
        if sha256(path) != feed["files"][path.name]["sha256"]:
            raise ValueError(f"Package checksum mismatch: {path.name}")
    subprocess.run([args.apk, "--keys-dir", key.parent, "verify", index, *packages], check=True)
    if args.output.exists():
        raise FileExistsError(args.output)
    full = args.profile == "full"
    with tempfile.TemporaryDirectory(prefix="hg1-rootfs-") as temp:
        scratch = Path(temp)
        root = scratch / "root"
        subprocess.run([args.unsquashfs, "-no-progress", "-processors", "2", "-d", root, rootfs], check=True)
        repositories = scratch / "repositories"
        repositories.write_text(str(index.resolve()) + "\n")
        cmd = [args.apk, "--keys-dir", key.parent, "--network=no", "--cache=no", "--no-logfile",
               "--repositories-file", repositories, "--root", root, "--arch", "mips_mips32"]
        selected = list(FULL_PACKAGES) if full else []
        subprocess.run(cmd + ["add", "--no-scripts", "--upgrade", "tenda-hg1-port-policy", *selected], check=True)
        result = subprocess.check_output(cmd + ["query", "--installed", "--fields", "name,version",
                                                "--format", "json", "*"])
        observed = {item["name"]: item["version"] for item in json.loads(result)}
        versions = manifest["full_installed_packages" if full else "base_installed_packages"]
        if observed != versions:
            raise ValueError("Resolved package names or versions differ")
        finish_install(root)
        block_size = manifest["squashfs_block_bytes"]["full" if full else "minimal"]
        built = scratch / "filesystem"
        subprocess.run([args.mksquashfs, root, built, "-no-progress", "-processors", "2", "-nopad",
                        "-noappend", "-root-owned", "-comp", "xz", "-Xpreset", "9", "-Xe", "-Xlc", "0",
                        "-Xlp", "2", "-Xpb", "2", "-b", str(block_size), "-no-xattrs",
                        "-all-time", str(EPOCH), "-mkfs-time", str(EPOCH)], check=True)
        expected = manifest["full_rootfs" if full else "minimal_rootfs"]
        if sha256(built) != expected["sha256"] or built.stat().st_size != expected["bytes"]:
            raise ValueError("Reconstructed SquashFS differs from the candidate")
        with args.output.open("xb") as out:
            out.write(built.read_bytes())
    print(f"{expected['sha256']}  {args.output}")


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", type=Path, required=True, help="Previously verified candidate directory")
    parser.add_argument("--base", type=Path, required=True, help="Directory with signed base manifest and SquashFS")
    parser.add_argument("--feed", type=Path, required=True, help="Extracted packages/ directory from the verified candidate")
    parser.add_argument("--profile", choices=("full", "ethernet-base"), required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--apk", type=Path, required=True)
    parser.add_argument("--mksquashfs", type=Path, required=True)
    parser.add_argument("--unsquashfs", default="unsquashfs")
    reproduce(parser.parse_args())
