#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Refuse source drift before reproducing the archived diagnostic test."""
from pathlib import Path
import hashlib
import json

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
contract = json.loads((HERE / 'source-contract.json').read_text())
for entry in contract['files']:
    data = (ROOT / entry['path']).read_bytes()
    if len(data) != entry['bytes'] or hashlib.sha256(data).hexdigest() != entry['sha256']:
        raise SystemExit('Pinned diagnostic input changed: ' + entry['path'])
build = json.loads((HERE / 'build.json').read_text())
for name, key in [('luna_hg1_optics.inc', 'owner'), ('hg1_adc_observe.inc', 'observer')]:
    data = (HERE / name).read_bytes()
    entry = build['diagnostic'][key]
    if len(data) != entry['bytes'] or hashlib.sha256(data).hexdigest() != entry['sha256']:
        raise SystemExit('Physical diagnostic source changed: ' + name)
print('Pinned sequence and physical diagnostic owner: PASS')
