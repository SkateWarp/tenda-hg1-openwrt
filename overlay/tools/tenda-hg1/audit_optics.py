#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Read archived HG1 inputs and emit a value-free optical compatibility report.

No vendor program executes. The only executable built/run is this checkout's
rtk_factory, compiled for the host and pointed at a temporary regular file.
The existing reverse-engineering project supplies its pinned JFFS2 extractor.
No raw backup, identity, password, or calibration value is written to output.
"""
import argparse
import hashlib
import importlib
import json
from pathlib import Path
import stat
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SECTIONS = (
    '.text.rtl8290b_apc_init',
    '.text.rtl8290b_user_parameter_init',
    '.text.rtl8290b_fsuDoneFlag_check',
    '.text.rtl8290b_tx_mod_bias_set',
)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def read_regular(path, maximum=1024 * 1024):
    with Path(path).open('rb') as stream:
        import os
        info = os.fstat(stream.fileno())
        if not stat.S_ISREG(info.st_mode) or not 0 < info.st_size <= maximum:
            raise ValueError('input must be a nonempty bounded regular file')
        data = stream.read(maximum + 1)
    if len(data) != info.st_size:
        raise ValueError('input size changed while reading')
    return data


def elf_sections(data):
    if len(data) < 52 or data[:7] != b'\x7fELF\x01\x02\x01':
        raise ValueError('module must be big-endian ELF32')
    h = struct.unpack_from('>HHIIIIIHHHHHH', data, 16)
    off, entsize, count, names_index = h[5], h[10], h[11], h[12]
    if h[1] != 8 or entsize != 40 or not 0 < count <= 4096 or names_index >= count:
        raise ValueError('unexpected module section header')
    if off > len(data) or count * entsize > len(data) - off:
        raise ValueError('module sections exceed input')
    headers = [struct.unpack_from('>10I', data, off + i * entsize) for i in range(count)]
    def extract(header):
        start, size = header[4:6]
        if start > len(data) or size > len(data) - start:
            raise ValueError('module section exceeds input')
        return data[start:start + size]
    names = extract(headers[names_index])
    result = {}
    for header in headers:
        if header[0] >= len(names):
            raise ValueError('module section name exceeds table')
        name = names[header[0]:].split(b'\0', 1)[0].decode('ascii')
        if name in SECTIONS:
            if name in result:
                raise ValueError('duplicate module evidence section')
            raw = extract(header)
            result[name] = {'offset': header[4], 'bytes': len(raw), 'sha256': sha(raw)}
    if not set(SECTIONS[:3]).issubset(result):
        raise ValueError('required module evidence section missing')
    return result


def audit(args):
    re_root = args.re_source.resolve()
    sys.path.insert(0, str(re_root / 'tools'))
    extractor = importlib.import_module('extract_rtl8290b_parameters')
    lock_raw = read_regular(re_root / 'config/rtl8290b-parameters-lock.json')
    lock = json.loads(lock_raw)
    startup_raw = read_regular(re_root / 'config/rtl8290b-startup-lock.json')
    startup = json.loads(startup_raw)
    backup = read_regular(args.factory_backup)
    # This checks the exact archived partition, active dirent/inode, all JFFS2
    # CRCs, bounded zlib reconstruction and the pinned complete optical file.
    optical = extractor.historical_file(backup, lock['historical_config'])
    modules = {}
    for release in ('2021', '2022', '2026'):
        root = getattr(args, 'rootfs_' + release)
        data = read_regular(root / 'lib/modules/europa_drv.ko')
        sections = elf_sections(data)
        modules[release] = {'bytes': len(data), 'sha256': sha(data), 'sections': sections}
        if release == '2026':
            extractor.verify_module(data, lock['optical_module'])
            if sha(data) != startup['optical_module']['sha256']:
                raise ValueError('2026 module differs from pinned startup evidence')
            pinned = {s['name']: s for s in startup['optical_module']['sections']}
            if set(sections) != set(SECTIONS):
                raise ValueError('2026 combined-current setter missing')
            for name, section in sections.items():
                expect = pinned[name]
                if (section['offset'], section['bytes'], section['sha256']) != (
                        expect['offset'], expect['size'], expect['sha256']):
                    raise ValueError('startup evidence section differs from archive')
    source = ROOT / 'package/utils/gpon-provision/src/rtk_factory.c'
    queries = []
    with tempfile.TemporaryDirectory(prefix='hg1-factory-audit-') as td:
        td = Path(td)
        copy = td / 'factory.bin'
        copy.write_bytes(backup)
        exe = td / 'rtk_factory'
        built = subprocess.run(['cc', '-O2', '-Wall', '-Wextra', str(source),
                                *[str(source.with_name(name)) for name in (
                                    'hg1_optics.c', 'hg1_optics_backend.c',
                                    'hg1_optics_sequence.c', 'hg1_optics_replay.c')],
                                '-lz', '-o', str(exe)],
                               capture_output=True, timeout=60)
        if built.returncode:
            raise ValueError('host rtk_factory compilation failed; diagnostics suppressed')
        for verb in ('mac', 'sn', 'vendor_id', 'model', 'hw_ver', 'loid',
                     'loid_passwd', 'ploam_passwd', 'optical_cal', 'laser_cal',
                     'hg1_optics_plan', 'hg1_optics_replay'):
            result = subprocess.run([str(exe), '-p', str(copy), verb],
                                    capture_output=True, timeout=15)
            item = {'verb': verb, 'returncode': result.returncode}
            if verb in ('optical_cal', 'laser_cal'):
                item['emitted_values'] = bool(result.stdout.strip())
            if verb == 'laser_cal':
                item['error_class'] = ('outside_dac_range' if b"outside the DAC's range" in result.stderr
                                       else 'none' if not result.returncode else 'other_suppressed')
            if verb == 'hg1_optics_plan' and result.returncode == 0:
                plan = json.loads(result.stdout)
                item['plan_valid'] = plan.get('plan_valid') is True
                item['initial_register_count'] = plan.get('initial_register_count')
                item['hardware_qualified'] = plan.get('hardware_qualified') is True
                if not item['plan_valid'] or item['hardware_qualified']:
                    raise ValueError('HG1 plan did not preserve the offline contract')
            if verb == 'hg1_optics_replay' and result.returncode == 0:
                replay = json.loads(result.stdout)
                for key in ('simulated', 'hardware_access', 'transmission_enabled', 'cold_configured',
                            'post_cold_configured', 'fsu_pending', 'ddm_cycle_completed', 'ddm_scope'):
                    item[key] = replay.get(key)
                if (not item['simulated'] or item['hardware_access'] or item['transmission_enabled']
                        or not item['cold_configured'] or not item['post_cold_configured']):
                    raise ValueError('HG1 replay did not preserve the offline contract')
            if verb.startswith('hg1_optics_') and result.returncode:
                raise ValueError('HG1 archived adapter/replay test failed')
            queries.append(item)
        exported = td / 'unit-parameters.bin'
        result = subprocess.run([str(exe), '-p', str(copy), 'hg1_optics_export', str(exported)],
                                capture_output=True, timeout=15)
        if result.returncode or exported.read_bytes() != optical[:1566] or exported.stat().st_mode & 0o077:
            raise ValueError('Private per-unit export differs from the independently reconstructed file')
        queries.append({'verb':'hg1_optics_export','returncode':0,'prefix_bytes':1566,
                        'matches_independent_extractor':True,'private_file_mode':True})
    bias, modulation = struct.unpack_from('>II', optical, 0x606)
    under_minimum = lambda value: value * 4096 // 50000 < 16
    return {
        'schema_version': 1,
        'scope': 'offline archived regular files; no vendor execution, network, device, signing, or flashing',
        'value_policy': 'unit identifiers, passwords, optical values and raw vendor output suppressed',
        'rtk_factory_source_sha256': sha(read_regular(source)),
        'evidence_locks_sha256': {'parameters': sha(lock_raw), 'startup': sha(startup_raw)},
        'factory_backup_bytes': len(backup),
        'factory_backup_matches_pinned_historical_unit': True,
        'optical_file_bytes': len(optical),
        'optical_file_provenance_and_jffs2_crcs_verified': True,
        'stock_modules': modules,
        'stock_2021_and_2022_modules_identical': modules['2021']['sha256'] == modules['2022']['sha256'],
        'parser_queries': queries,
        'fork_current_assumption_checks': {
            'offset_0x606_exceeds_or_equals_50000': bias >= 50000,
            'offset_0x60a_exceeds_or_equals_50000': modulation >= 50000,
            'offset_0x606_below_minimum_dac': under_minimum(bias),
            'offset_0x60a_below_minimum_dac': under_minimum(modulation),
        },
        'stock_initial_apc_uses_temperature_table': optical[1400 + 101] == 1,
        'format_findings': {
            'initial_apc': 'temperature-selected table at 1024 when file[1501] == 1; otherwise 12-bit codes at 1420..1423',
            'offset_1546': 'GPON FSU target; it is transformed by runtime temperature and adjustment logic before DAC programming',
            'offset_1554': 'FSU target used for stock internal modes 1 and 2',
            'insufficient_contract': 'rtk_factory CAL_IBIAS/CAL_IMOD direct-current interpretation does not reproduce HG1 APC/FSU startup',
        },
        'calibration_qualified': False,
        'optical_activation_performed_by_audit': False,
        'port_policy': 'HG1 per-unit runtime is implemented separately; this audit exercises only host extraction and simulated replay',
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--re-source', type=Path, required=True)
    parser.add_argument('--factory-backup', type=Path, required=True)
    for release in ('2021', '2022', '2026'):
        parser.add_argument('--rootfs-' + release, type=Path, required=True)
    args = parser.parse_args()
    try:
        report = audit(args)
    except (OSError, ValueError, KeyError, struct.error, subprocess.SubprocessError) as error:
        # No traceback or raw subprocess output: it may contain factory values.
        print(json.dumps({'audit_completed': False, 'error_type': type(error).__name__}), file=sys.stderr)
        return 1
    print(json.dumps(report, indent=2, sort_keys=True))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
