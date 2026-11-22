#!/usr/bin/env python3
"""Run the completed-RX policy cases with a prepared HG1 OpenWrt build tree."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tree", type=Path, help="prepared OpenWrt tree with HG1 sources and MIPS toolchain")
    tree = parser.parse_args().tree.resolve()
    cases = Path(__file__).resolve().with_name("completed_rx_policy.c")
    support = tree / "tools/tenda-hg1"
    with tempfile.TemporaryDirectory(prefix="hg1-completed-rx-") as directory:
        root = Path(directory)
        # The existing component runner discovers its build inputs from its own path.
        for name in ("target", "build_dir", "staging_dir"):
            (root / name).symlink_to(tree / name, target_is_directory=True)
        fixture = root / "tools/tenda-hg1"
        fixture.mkdir(parents=True)
        for name in ("test_tx_lifetime.py", "mips_test_runtime.c",
                     "rx_binding_test_boundary.h", "packet_policy_test_boundary.h"):
            (fixture / name).symlink_to(support / name)
        shutil.copyfile(support / "test_rx_ingress.py", fixture / "test_rx_ingress.py")
        (fixture / "candidate_rx_ingress.c").symlink_to(support / "rx_ingress_test.c")
        shutil.copyfile(cases, fixture / "rx_ingress_test.c")
        env = os.environ.copy()
        env.pop("HG1_RX_SOURCE_TREE", None)
        subprocess.run([sys.executable, "-B", str(fixture / "test_rx_ingress.py")],
                       env=env, check=True)


if __name__ == "__main__":
    main()
