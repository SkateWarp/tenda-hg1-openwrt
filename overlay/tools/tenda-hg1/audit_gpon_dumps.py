#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Read-only GPON comparison of three extracted HG1 root filesystems.

Only file fingerprints, public topology defaults and credential *field names*
are emitted. No firmware binary or extracted script is executed. This is not
an extractor, a provisioning generator, or a hardware compatibility verdict.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import xml.etree.ElementTree as ET


FILES = (
    'etc/scripts/insert_europa.sh', 'etc/insdrv.sh', 'etc/runomci.sh',
    'etc/runsdk.sh', 'etc/pondetect_judge.sh', 'etc/init.d/rc2',
    'etc/init.d/rc3', 'etc/omci_mib.cfg', 'etc/omci_custom_opt.conf',
    'etc/config_default.xml', 'etc/factory_default.xml',
    'etc/config_default_hs.xml', 'bin/omci_app',
    'lib/modules/omcidrv.ko', 'lib/modules/pf_rg.ko',
    'lib/modules/pf_rtk.ko',
)
PUBLIC_XML_FIELDS = frozenset((
    'PON_MODE', 'DEVICE_TYPE', 'DUAL_MGMT_MODE',
    'OMCI_CUSTOM_BDP', 'OMCI_CUSTOM_ME',
))
IDENTITY_FIELD_NAMES = (
    'GPON_SN', 'GPON_PLOAM_PASSWD', 'LOID', 'LOID_OLD',
    'LOID_PASSWD', 'LOID_PASSWD_OLD',
)
SHARED = (
    'etc/scripts/insert_europa.sh', 'etc/insdrv.sh', 'etc/init.d/rc2',
    'etc/omci_mib.cfg', 'etc/omci_custom_opt.conf', 'etc/config_default_hs.xml',
)


def fingerprint(path):
    if not path.is_file():
        return {'present': False}
    data = path.read_bytes()
    return {'present': True, 'bytes': len(data),
            'sha256': hashlib.sha256(data).hexdigest()}


def public_xml(path):
    """Never serialize an arbitrary XML attribute, subtree or credential."""
    result = {}
    for node in ET.parse(path).iter():
        name = node.attrib.get('Name')
        if name in PUBLIC_XML_FIELDS:
            value = node.attrib.get('Value', '')
            if not re.fullmatch(r'[0-9]{1,8}', value):
                raise ValueError('unexpected nonnumeric public XML field: ' + name)
            result[name] = int(value)
    return result


def normalized_identity_script(data, remove_restart=False):
    lines = [line.strip() for line in data.splitlines() if line.strip()]
    if remove_restart:
        lines = [line for line in lines
                 if line not in ('killall -9 omci_app', 'sleep 1')]
    return lines


def inspect_root(root):
    files = {name: fingerprint(root / name) for name in FILES}
    for required in FILES:
        if required not in ('etc/pondetect_judge.sh', 'lib/modules/pf_rtk.ko'):
            if not files[required]['present']:
                raise ValueError('required evidence missing: ' + str(root / required))
    xml = {name: public_xml(root / name) for name in (
        'etc/config_default.xml', 'etc/factory_default.xml',
        'etc/config_default_hs.xml')}
    identity = (root / 'etc/runomci.sh').read_text()
    queue_lines = [line.split() for line in
                   (root / 'etc/omci_mib.cfg').read_text().splitlines()
                   if re.match(r'^!\s+277\s+', line)]
    queues = [int(line[2], 0) for line in queue_lines]
    europa = (root / 'etc/scripts/insert_europa.sh').read_text()
    public_wiring = {}
    for name in ('I2C_PORT', 'INTR_PIN', 'TXDIS_PIN', 'TXPWR_PIN'):
        matches = re.findall(r'\b' + name + r'\s*=\s*([0-9]+)\b', europa)
        public_wiring[name] = sorted(set(map(int, matches)))
    return {'root': str(root), 'files': files, 'public_xml': xml,
            'identity_mib_fields': [name for name in IDENTITY_FIELD_NAMES
                                    if re.search(r'mib get ' + name + r'\b', identity)],
            'europa_module_parameters': public_wiring,
            'omci_priority_queue_overrides': {
                'count': len(queues), 'instance_ids': queues,
                'physical_uni_inventory_proven': False,
            },
            'restarts_omci_app': 'killall -9 omci_app' in identity,
            'omci_restart_wait_seconds': 1 if 'sleep 1' in identity else None}


def compare(roots):
    data = {version: inspect_root(root) for version, root in roots.items()}
    checks = []

    def check(name, passed):
        checks.append({'name': name, 'pass': bool(passed)})

    for name in SHARED:
        check('identical_all_three:' + name,
              len({item['files'][name]['sha256'] for item in data.values()}) == 1)
    check('runomci_v21_v22_identical',
          data['2021']['files']['etc/runomci.sh'] == data['2022']['files']['etc/runomci.sh'])
    scripts = {v: (r / 'etc/runomci.sh').read_text() for v, r in roots.items()}
    check('runomci_v26_only_restart_and_whitespace_delta',
          normalized_identity_script(scripts['2022']) ==
          normalized_identity_script(scripts['2026'], remove_restart=True)
          and data['2026']['restarts_omci_app']
          and data['2026']['omci_restart_wait_seconds'] == 1)
    check('identity_dynamic_mib_all_three',
          all(item['identity_mib_fields'] == list(IDENTITY_FIELD_NAMES)
              for item in data.values()))
    check('europa_wiring_all_three', all(item['europa_module_parameters'] == {
        'I2C_PORT': [1], 'INTR_PIN': [29], 'TXDIS_PIN': [13], 'TXPWR_PIN': [0]}
        for item in data.values()))
    check('public_gpon_defaults_all_three', all(
        item['public_xml']['etc/config_default_hs.xml'].get('PON_MODE') == 1
        and item['public_xml']['etc/config_default.xml'] == {
            'DEVICE_TYPE': 0, 'DUAL_MGMT_MODE': 1,
            'OMCI_CUSTOM_BDP': 136, 'OMCI_CUSTOM_ME': 524288}
        for item in data.values()))
    check('conflicting_default_device_type_all_three', all(
        item['public_xml']['etc/config_default.xml'].get('DEVICE_TYPE') == 0
        and item['public_xml']['etc/factory_default.xml'].get('DEVICE_TYPE') == 1
        for item in data.values()))
    check('priority_queue_overrides_identical_not_uni_inventory', all(
        item['omci_priority_queue_overrides']['instance_ids'] == list(range(65280, 65344))
        for item in data.values()))
    check('rg_present_rtk_absent_all_three', all(
        item['files']['lib/modules/pf_rg.ko']['present']
        and not item['files']['lib/modules/pf_rtk.ko']['present']
        for item in data.values()))
    for name in ('bin/omci_app', 'lib/modules/omcidrv.ko', 'lib/modules/pf_rg.ko'):
        check('binary_fingerprints_differ_all_three:' + name,
              len({item['files'][name]['sha256'] for item in data.values()}) == 3)
    check('pondetect_judge_only_v26',
          [data[v]['files']['etc/pondetect_judge.sh']['present']
           for v in ('2021', '2022', '2026')] == [False, False, True])
    return {'schema': 1, 'pass': all(c['pass'] for c in checks),
            'scope': 'offline extracted userspace evidence; no target execution',
            'firmware': data, 'checks': checks,
            'limits': [
                'matching scripts do not establish kernel or OMCI binary equivalence',
                'default XML does not prove per-unit effective bridge/router mode',
                'MIB queue overrides do not prove a physical UNI inventory',
                'V21/V22 cold constructor has not been instruction-traced here',
                'no identity values, calibration blobs, or private firmware copied',
            ]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--v21', type=Path,
                        default=Path('/home/anyelo/Firmware Work/FW tenda 2021'))
    parser.add_argument('--v22', type=Path, default=Path('/tmp/ont-tenda-fw2022-stock-rootfs'))
    parser.add_argument('--v26', type=Path, default=Path('/tmp/ont-tenda-fw2026-stock-rootfs'))
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    report = compare({'2021': args.v21, '2022': args.v22, '2026': args.v26})
    encoded = json.dumps(report, indent=2, sort_keys=True) + '\n'
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(encoded)
    print(json.dumps({'pass': report['pass'], 'checks': report['checks']}, indent=2))
    return 0 if report['pass'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
