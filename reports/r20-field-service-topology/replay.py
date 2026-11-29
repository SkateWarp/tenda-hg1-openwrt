#!/usr/bin/env python3
"""Replay the captured bridge edges on native and big-endian MIPS test builds."""

import argparse
import importlib.util
from pathlib import Path
import tempfile
from shutil import copyfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, help="Prepared r20 OpenWrt kernel and test tree")
    args = parser.parse_args()
    build = args.build.resolve()
    test_dir = build / "tools/tenda-hg1"
    spec = importlib.util.spec_from_file_location("service_tests", test_dir / "test_omci_services.py")
    tests = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(tests)
    fixture = Path(__file__).with_name("early-bridge.c").resolve()
    with tempfile.TemporaryDirectory(prefix="hg1-field-service-") as temp:
        root = Path(temp)
        for name in ("build_dir", "staging_dir", "target"):
            (root / name).symlink_to(build / name, target_is_directory=True)
        lab = root / "tools/tenda-hg1"
        lab.mkdir(parents=True)
        for name in ("omci_service_test.c", "mips_test_runtime.c"):
            (lab / name).symlink_to(test_dir / name)
        copyfile(fixture, lab / fixture.name)
        tests.ROOT = root
        tests.OmciServiceTests().run_service(fixture.name)


if __name__ == "__main__":
    main()
