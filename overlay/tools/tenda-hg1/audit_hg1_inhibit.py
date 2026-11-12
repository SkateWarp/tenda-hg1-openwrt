#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Observe cold TXDIS writes on a synthetic bus; never access an ONT or unit data.

The observer wraps the real portable backend's write/inhibit callbacks. It
does not alter its sequence or claim that a GPIO level proves optical silence.
Archived scripts are read as text; vendor programs are never executed.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import resource
import subprocess
import tempfile

from audit_optics import read_regular

ROOT = Path(__file__).resolve().parents[2]
SRC = ROOT / 'package/utils/gpon-provision/src'
HARNESS = r'''
#include "hg1_optics_backend.h"
#include <stdio.h>
static int observer_create(const uint8_t *, size_t, unsigned,
 const struct hg1_optics_bus *, struct hg1_optics_backend **);
/* Reuse only the existing synthetic memory bus, interposing at its public
 * backend-construction boundary. No hardware backend is linked. */
#define hg1_optics_backend_create observer_create
#include "hg1_optics_replay.c"
#undef hg1_optics_backend_create
static int (*original_write)(void *, unsigned, uint8_t);
static int (*original_inhibit)(void *);
static unsigned inhibits, disabled, reset, disable_after_inhibit;
static int observed_inhibit(void *context) {
 int ret = original_inhibit(context);
 if (!ret) inhibits++;
 return ret;
}
static int observed_write(void *context, unsigned reg, uint8_t value) {
 if (reg == 0x27b && (value & 0x10)) {
  disabled++;
  if (inhibits) disable_after_inhibit++;
 }
 if (reg == 0x399 && (value & 1)) reset++;
 return original_write(context, reg, value);
}
static int observer_create(const uint8_t *data, size_t size, unsigned mode,
 const struct hg1_optics_bus *bus, struct hg1_optics_backend **out) {
 struct hg1_optics_bus observed = *bus;
 original_write = bus->write; original_inhibit = bus->inhibit;
 observed.write = observed_write; observed.inhibit = observed_inhibit;
 return hg1_optics_backend_create(data, size, mode, &observed, out);
}
int main(void) {
 uint8_t data[1566] = {0};
 struct hg1_optics_replay_summary result;
 data[512]=133;data[264]=0x9c;data[265]=0x40;data[1440]=1;data[1356]=0x20;
 int ret = hg1_optics_cold_replay(data, sizeof(data), 0, &result);
 if (ret || !disabled || disabled != disable_after_inhibit || !reset ||
     !result.simulated || result.hardware_access || result.transmission_enabled) return 1;
 printf("{\"replay_completed\":true,\"inhibit_callbacks\":%u,"
        "\"txdis_pin_disable_writes\":%u,\"disable_writes_after_inhibit\":%u,"
        "\"chip_reset_requests\":%u,\"hardware_access\":false}\n",
        inhibits, disabled, disable_after_inhibit, reset);
 return 0;
}
'''


def audit(args):
    wiring, digests = {}, {}
    expected = dict(I2C_PORT=1, INTR_PIN=29, TXDIS_PIN=13, TXPWR_PIN=0)
    for year in ('2021', '2022', '2026'):
        source = read_regular(getattr(args, 'rootfs_' + year) / 'etc/scripts/insert_europa.sh')
        text = source.decode('ascii')
        found = {}
        for key in expected:
            values = re.findall(r'\b' + key + r'=(\d+)\b', text)
            if len(values) != 1:
                raise ValueError('ambiguous archived wiring')
            found[key] = int(values[0])
        if found != expected:
            raise ValueError('archived wiring differs')
        wiring[year] = found
        digests[year] = hashlib.sha256(source).hexdigest()
    with tempfile.TemporaryDirectory(prefix='hg1-inhibit-audit-') as name:
        tmp = Path(name)
        (tmp / 'observer.c').write_text(HARNESS)
        subprocess.run(['cc', '-std=gnu11', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                        '-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie',
                        '-I', str(SRC), str(tmp / 'observer.c'),
                        *[str(SRC / n) for n in ('hg1_optics.c', 'hg1_optics_backend.c',
                                                 'hg1_optics_sequence.c')],
                        '-o', str(tmp / 'observer')], check=True, capture_output=True)
        observed = subprocess.run([str(tmp / 'observer')], check=True, capture_output=True, timeout=30)
    return dict(schema_version=1, passed=True, scope='offline synthetic callback observer and archived script text',
                wiring=wiring, archived_script_sha256=digests,
                archived_scripts_identical=len(set(digests.values())) == 1,
                synthetic=json.loads(observed.stdout), unit_calibration_read=False,
                physical_bridge_shipped=False, optical_silence_qualified=False,
                blocking_reason='cold_sequence_disables_txdis_pin_independent_physical_veto_unqualified',
                register_semantics_source='rtl9602c-linux/docs/rtl8290b.md: stock lifecycle and physical veto contract')


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    parser = argparse.ArgumentParser(description=__doc__)
    for year in ('2021', '2022', '2026'):
        parser.add_argument('--rootfs-' + year, type=Path, required=True)
    args = parser.parse_args()
    try:
        report = audit(args)
    except (OSError, ValueError, KeyError, subprocess.SubprocessError):
        report = dict(passed=False, error='offline_inhibit_audit_failed')
    print(json.dumps(report, indent=2, sort_keys=True))
    return 0 if report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
