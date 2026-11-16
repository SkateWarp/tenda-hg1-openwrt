#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Prepare the exact graceful-shutdown candidate with fresh saved-configuration facts.

Device actions require the separately recorded user identity-save notification.
Local verification does not import the device helpers or open a network connection.
"""
import argparse
import hashlib
import importlib.util
import json
import os
from pathlib import Path, PurePosixPath
import re
import resource
import shlex
import subprocess
import sys
import tarfile

resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
os.umask(0o077)
HERE = PRIVATE = SIGNED = PREVIOUS = ARTIFACTS = None
KEY = '5B074185254A4F547B19C097F4411AB23DA53EF2'
SOURCE = '6a25ffd09ee594a638e72008e1e90b6e71365e65'
QUALIFICATION = '09ff8d778c518cd934a98ee84b6f925ba3c64b0e'
EXPECTED = {'bytes': 5284095, 'sha256': '76a120c17ebe4857d25b8e0cb900415a583273707091771b8c7c1e5986fa0ca8'}
PAYLOADS = {'kernel': '03e36d178809dce031eaee501af4d19fe12a58723afbbe1499f05d2a2ccef885',
            'root': '73bf225463a34259b6c05aaa3de225d8b574089591cf408ce670013e3db59a26'}
HELPERS = {'context.py': '7b6974e875d262f325bd59ff51705f8678cb78eadc3210ce9ed6401d3f775930',
           'backup.py': '2a8a6eeda0e1e099369d98156b091f73d36e1b71b8ee1a01fcd1782b865d579e',
           'install_candidate.py': 'e404c8960f9594c01c2a2f32addf395c74e0c119db7a5cb0a451c3dec9cd44ed'}


def read(path):
    return json.loads(path.read_text())


def write(path, value):
    path.write_text(json.dumps(value, indent=2) + '\n')


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verified_signature(manifest, signature):
    result = subprocess.run(['gpg', '--batch', '--no-auto-key-retrieve', '--status-fd', '1', '--verify',
                             str(signature), str(manifest)], capture_output=True, text=True)
    valid = any(line.split()[:3] == ['[GNUPG:]', 'VALIDSIG', KEY] for line in result.stdout.splitlines())
    if result.returncode or not valid:
        raise ValueError('Candidate manifest signature did not match the pinned signing key')


def local_candidate(directory=None):
    directory = SIGNED if directory is None else directory
    image = directory / 'hg1-sysupgrade.bin'
    verified_signature(directory / 'SHA256SUMS', directory / 'SHA256SUMS.asc')
    sums = {}
    for line in (directory / 'SHA256SUMS').read_text().splitlines():
        sha, name = line.split('  ', 1)
        if name in sums or not re.fullmatch('[0-9a-f]{64}', sha):
            raise ValueError('Malformed candidate digest manifest')
        sums[name] = sha
    for name in ('hg1-sysupgrade.bin', 'qualification-source-verification.json', 'compiled-source-verification.json'):
        if digest(directory / name) != sums.get(name):
            raise ValueError('Signed member changed: ' + name)
    if image.stat().st_size != EXPECTED['bytes'] or digest(image) != EXPECTED['sha256']:
        raise ValueError('The image is not the qualified graceful-shutdown candidate')
    for name, sha in [('qualification-source-verification.json', QUALIFICATION), ('compiled-source-verification.json', SOURCE)]:
        value = read(directory / name)
        if value != {'sha': sha, 'verified': True, 'reason': 'valid'}:
            raise ValueError('Unexpected source verification record: ' + name)
    if (directory / 'repository-verification.json').read_bytes() != (directory / 'qualification-source-verification.json').read_bytes():
        raise ValueError('Legacy helper verification alias changed')
    with tarfile.open(image) as archive:
        members = archive.getmembers()
        names = ['sysupgrade-tenda_hg1/' + n for n in ('CONTROL', 'LAYOUT', 'SHA256SUMS', 'kernel', 'root')]
        if sorted(m.name for m in members) != sorted(names) or not all(m.isfile() for m in members):
            raise ValueError('Unexpected sysupgrade archive contents')
        for name, sha in PAYLOADS.items():
            data = archive.extractfile('sysupgrade-tenda_hg1/' + name).read()
            if hashlib.sha256(data).hexdigest() != sha:
                raise ValueError('Unexpected firmware payload: ' + name)
    for name, sha in HELPERS.items():
        if digest(PREVIOUS / name) != sha:
            raise ValueError('Prior device helper changed: ' + name)
    return {'status': 'PASS', 'image': EXPECTED, 'source_commit': SOURCE, 'qualification_commit': QUALIFICATION,
            'device_helpers_imported': False, 'device_access': False}


def require_saved_identity():
    marker = PRIVATE / 'identity-status.json'
    if not marker.is_file():
        raise ValueError('Identity-save notification is pending; no device operation was started')
    value = read(marker)
    if value.get('status') != 'saved_by_user' or value.get('source') != 'explicit_user_notification':
        raise ValueError('Identity editing is not recorded as finished by the user')


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def helpers():
    require_saved_identity()
    local_candidate()
    sys.path.insert(0, str(PREVIOUS))
    installer = load_module('completed_receive_installer', PREVIOUS / 'install_candidate.py')
    backup = load_module('completed_receive_backup', PREVIOUS / 'backup.py')
    installer.HERE = backup.HERE = PRIVATE
    installer.BACKUP = PRIVATE / 'before-v2-private'
    installer.ARTIFACTS = ARTIFACTS
    installer.SIGNED = SIGNED
    installer.WATCH = HERE / 'serial'
    return installer, backup


def fresh_facts(installer, client):
    facts = read(PREVIOUS / 'installed-private.json')['facts']
    previous = read(PREVIOUS / 'started-private.json')
    previous_parts = previous['expected_new_slots']
    if (previous['image']['sha256'] != 'b08153d04a480f10dc94a928ab28ce0e250cb73767515018f16f36179f7c6afe'
            or not isinstance(previous_parts, list) or len(previous_parts) != 2
            or not all(isinstance(value, str) and re.fullmatch('[0-9a-f]{64}', value) for value in previous_parts)):
        raise ValueError('The previous physical installation record differs')
    facts['kernel_partition_sha256'], facts['rootfs_partition_sha256'] = previous_parts
    names = set(facts['runtime_files'])
    config_files = installer.r.run(client, 'find /etc/config -maxdepth 1 -type f -print').splitlines()
    for path in config_files:
        if not re.fullmatch(r'/etc/config/[A-Za-z0-9_-]+(?:\.apk-new)?', path):
            raise ValueError('Unexpected UCI configuration filename')
        names.add(path.lstrip('/'))
    for name in names:
        path = PurePosixPath(name)
        if path.is_absolute() or '..' in path.parts or '\n' in name:
            raise ValueError('Unexpected saved runtime path')
    paths = ' '.join(shlex.quote('/' + name) for name in sorted(names))
    output = installer.r.run(client, 'sha256sum ' + paths)
    values = {name.lstrip('/'): sha for sha, name in (line.split(None, 1) for line in output.splitlines())}
    if set(values) != names or not all(re.fullmatch('[0-9a-f]{64}', sha) for sha in values.values()):
        raise ValueError('Incomplete current configuration snapshot')
    facts['runtime_files'] = values
    return facts


def backup_current(installer, backup):
    if (PRIVATE / 'before-v2-private').exists() or (PRIVATE / 'saved-facts-private.json').exists():
        raise ValueError('A snapshot already exists; do not overwrite it')
    with installer.h.connect(installer.x.facts) as client:
        installer.x.modern_ready(client)
        if installer.r.run(client, 'uci -q changes').strip():
            raise ValueError('Uncommitted UCI changes remain')
        facts = fresh_facts(installer, client)
        installer.h.verify_boot(client, facts, 'before-completed-receive-update', require_unstarted_optics=False)
    write(PRIVATE / 'saved-facts-private.json', facts)
    installer.x.facts = facts
    backup.main()


def restore_facts(installer):
    installer.x.facts = read(PRIVATE / 'saved-facts-private.json')


def preflight(installer):
    restore_facts(installer)
    baseline = read(PRIVATE / 'before-v2-private/manifest.json')
    if baseline['status'] != 'PASS':
        raise ValueError('The fresh backup is incomplete')
    with installer.h.connect(installer.x.facts) as client:
        boot = installer.x.modern_ready(client)
        if boot != baseline['boot']['boot_id'] or installer.r.nor_hashes(client) != baseline['partition_sha256']:
            raise ValueError('Device state changed since the fresh backup')
        installer.h.verify_boot(client, installer.x.facts, 'completed-receive-preflight', require_unstarted_optics=False)
        remote = installer.upload(client, SIGNED / 'hg1-sysupgrade.bin', EXPECTED)
        if installer.r.nor_hashes(client) != baseline['partition_sha256'] or installer.r.run(client, 'uci -q changes').strip():
            raise ValueError('Device state changed while staging')
        installer.t.panel.check_inhibit(client)
    write(PRIVATE / 'preflight-private.json', {'boot_id': boot, 'remote': remote, 'image': EXPECTED})
    write(PRIVATE / 'installed-upgrade-check.json', {'status': 'PASS', 'image': EXPECTED,
          'method': 'Installed sysupgrade -T over pinned SSH; fresh saved configuration and all seven NOR hashes retained'})


def main():
    global HERE, PRIVATE, SIGNED, PREVIOUS, ARTIFACTS
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('verify-local', 'backup', 'preflight', 'install'))
    parser.add_argument('--report-dir', type=Path, required=True)
    parser.add_argument('--state-dir', type=Path, required=True)
    parser.add_argument('--signed-inputs', type=Path, required=True)
    parser.add_argument('--previous-dir', type=Path, required=True)
    parser.add_argument('--artifacts-dir', type=Path, required=True)
    args = parser.parse_args()
    HERE, PRIVATE, SIGNED, PREVIOUS, ARTIFACTS = [p.resolve() for p in (args.report_dir, args.state_dir, args.signed_inputs, args.previous_dir, args.artifacts_dir)]
    if not all(p.is_dir() for p in (HERE, PRIVATE, SIGNED, PREVIOUS, ARTIFACTS)):
        parser.error('supply existing report, private state, signed-input, prior-helper and artifact directories')
    if args.action == 'verify-local':
        value = local_candidate()
        write(HERE / 'local-candidate-check.json', value)
        print(json.dumps(value))
        return
    installer, backup = helpers()
    if args.action == 'backup':
        backup_current(installer, backup)
    elif args.action == 'preflight':
        preflight(installer)
    else:
        restore_facts(installer)
        # The existing helper records started-private before launching exactly one sysupgrade.
        # An uncertain delivery retains that checkpoint and must be observed, never relaunched.
        installer.main()


if __name__ == '__main__':
    main()
