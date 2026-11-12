#!/usr/bin/env python3
"""Keep kernel and userspace copies of the tested optical sequencer identical."""
from pathlib import Path
import argparse

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'package/utils/gpon-provision/src'
TARGET = ROOT / 'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek/hg1'
NAMES = ('hg1_optics.h', 'hg1_optics_backend.h', 'hg1_optics_backend_compat.h',
         'hg1_optics_io.c', 'hg1_optics_sequence.h', 'hg1_optics_sequence.c')

def sync(check=False):
    TARGET.mkdir(exist_ok=True)
    for name in NAMES:
        content = (SOURCE / name).read_bytes()
        target = TARGET / name
        if check:
            if not target.is_file() or target.read_bytes() != content:
                raise ValueError('Optics source copies differ: ' + name)
        else:
            target.write_bytes(content)

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true')
    sync(parser.parse_args().check)
