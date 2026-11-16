#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check signed inputs and configuration capture without device helper imports."""
import argparse
from contextlib import nullcontext
import importlib.util
import json
from pathlib import Path
import shlex
import shutil
from types import SimpleNamespace


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--signed-inputs', type=Path, required=True)
    parser.add_argument('--previous-dir', type=Path, required=True)
    parser.add_argument('--work-dir', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    args.work_dir.mkdir(mode=0o700, exist_ok=False)
    spec = importlib.util.spec_from_file_location('rollout_under_test', Path(__file__).with_name('rollout.py'))
    controller = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(controller)
    controller.PREVIOUS = args.previous_dir
    controller.SIGNED = args.signed_inputs
    checks = []

    def passed(name):
        checks.append(name)

    def rejected(name, operation, text):
        try:
            operation()
        except ValueError as error:
            assert text in str(error), (name, str(error))
            passed(name)
        else:
            raise AssertionError(name + ' accepted invalid input')

    assert controller.local_candidate()['status'] == 'PASS'
    passed('qualified signed image and pinned payloads accepted')
    for name, file, message in [
        ('image byte changed', 'hg1-sysupgrade.bin', 'Signed member changed'),
        ('digest manifest changed', 'SHA256SUMS', 'manifest signature'),
        ('source verification changed', 'compiled-source-verification.json', 'Signed member changed'),
        ('legacy verification alias changed', 'repository-verification.json', 'verification alias changed'),
    ]:
        directory = args.work_dir / name.replace(' ', '-')
        shutil.copytree(args.signed_inputs, directory)
        path = directory / file
        body = bytearray(path.read_bytes())
        body[0] ^= 1
        path.write_bytes(body)
        rejected(name, lambda: controller.local_candidate(directory), message)

    prior = args.work_dir / 'prior-helpers'
    prior.mkdir()
    for name in controller.HELPERS:
        shutil.copyfile(args.previous_dir / name, prior / name)
    controller.PREVIOUS = prior
    with (prior / 'install_candidate.py').open('a') as stream:
        stream.write('\n# changed helper\n')
    rejected('changed device helper refused', controller.local_candidate, 'Prior device helper changed')
    shutil.copyfile(args.previous_dir / 'install_candidate.py', prior / 'install_candidate.py')

    controller.PRIVATE = args.work_dir / 'private-state'
    controller.PRIVATE.mkdir(mode=0o700)
    original_candidate = controller.local_candidate
    original_loader = controller.load_module
    def forbidden(*unused, **kwargs):
        raise AssertionError('pending identity allowed helper preparation')
    controller.local_candidate = controller.load_module = forbidden
    rejected('pending identity stops before local validation and helper imports', controller.helpers, 'notification is pending')
    marker = controller.PRIVATE / 'identity-status.json'
    marker.write_text(json.dumps({'status': 'editing', 'source': 'explicit_user_notification'}))
    rejected('editing status stops before helper imports', controller.helpers, 'not recorded as finished')
    marker.unlink()
    controller.local_candidate, controller.load_module = original_candidate, original_loader

    old = {'runtime_files': {'etc/config/gpon': '1' * 64, 'etc/config/network': '2' * 64},
           'protected_partitions': {'0': '3' * 64, '3': '4' * 64}}
    previous = {'image': {'sha256': 'b08153d04a480f10dc94a928ab28ce0e250cb73767515018f16f36179f7c6afe'},
                'expected_new_slots': ['5' * 64, '6' * 64]}
    def store_fixtures():
        (prior / 'installed-private.json').write_text(json.dumps({'facts': old}))
        (prior / 'started-private.json').write_text(json.dumps(previous))
    store_fixtures()
    current = {'etc/config/gpon': 'a' * 64, 'etc/config/network': 'b' * 64, 'etc/config/new_service': 'c' * 64, 'etc/config/gpon.apk-new': 'd' * 64}
    commands = []
    def run(client, command):
        commands.append(command)
        if command == 'find /etc/config -maxdepth 1 -type f -print':
            return '\n'.join('/' + name for name in current)
        words = shlex.split(command)
        assert words[0] == 'sha256sum'
        return '\n'.join(current[name.lstrip('/')] + '  ' + name for name in words[1:])
    installer = SimpleNamespace(r=SimpleNamespace(run=run))
    fresh = controller.fresh_facts(installer, None)
    assert fresh['runtime_files']['etc/config/gpon'] == 'a' * 64
    passed('changed saved identity hash replaces stale expectation')
    assert fresh['runtime_files']['etc/config/new_service'] == 'c' * 64
    passed('new UCI file enters preserved configuration inventory')
    assert fresh['runtime_files']['etc/config/gpon.apk-new'] == current['etc/config/gpon.apk-new']
    passed('APK pending configuration is preserved without loading it as UCI')
    assert fresh['protected_partitions'] == old['protected_partitions']
    passed('immutable partition pins retained')
    assert [fresh['kernel_partition_sha256'], fresh['rootfs_partition_sha256']] == previous['expected_new_slots']
    passed('previous physical firmware partition expectations retained')
    assert all(command.startswith(('find /etc/config ', 'sha256sum ')) for command in commands)
    passed('configuration snapshot issues read-only commands')

    previous['expected_new_slots'] = ['not-a-sha256']
    store_fixtures()
    rejected('malformed prior partition record refused', lambda: controller.fresh_facts(installer, None), 'installation record differs')
    previous['expected_new_slots'] = ['5' * 64, '6' * 64]
    store_fixtures()
    bad = SimpleNamespace(r=SimpleNamespace(run=lambda client, command: '/etc/config/not a UCI name'))
    rejected('unexpected UCI filename refused before hashing', lambda: controller.fresh_facts(bad, None), 'configuration filename')

    installer = SimpleNamespace(h=SimpleNamespace(connect=lambda facts: nullcontext(None)),
                                x=SimpleNamespace(facts={}, modern_ready=lambda client: 'boot'),
                                r=SimpleNamespace(run=lambda client, command: "gpon.identity.sn='TEST00000001'"))
    rejected('uncommitted UCI changes stop backup capture', lambda: controller.backup_current(installer, None), 'Uncommitted UCI')
    assert not (controller.PRIVATE / 'saved-facts-private.json').exists()
    passed('rejected capture leaves no fresh-facts checkpoint')
    report = {'status': 'PASS', 'checks': checks, 'check_count': len(checks), 'device_access': False,
              'device_helpers_imported': False, 'scope': 'Actual signed-input controls and synthetic saved-configuration transport; no device backup, serial open, sysupgrade or reboot.'}
    with args.output.open('x') as stream:
        stream.write(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report))


if __name__ == '__main__':
    main()
