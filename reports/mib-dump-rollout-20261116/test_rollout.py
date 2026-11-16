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
    previous = {'image': {'sha256': 'f8489f34eab004aa0462f50ff5c8714c4a2d5cb904f6ae5c02183b75256af3ab'},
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
    control = {'enabled': '1', 'running': 1, 'error': 0, 'pending': '',
               'fault': '0', 'changed_digest': False, 'hash_reads': 0,
               'leak_secret': False, 'versions': True, 'writable_boot': False,
               'bad_saved': False, 'bad_root': False}
    live_commands = []
    def active_run(client, command, timeout=35):
        live_commands.append(command)
        if command == 'uci -q changes': return control['pending']
        if command == 'uci -q get gpon.optical.enabled': return control['enabled']
        if command == 'sha256sum /etc/config/gpon':
            control['hash_reads'] += 1
            return ('e' if control['changed_digest'] and control['hash_reads'] > 1 else 'd') * 64 + '  /etc/config/gpon'
        if command == '/etc/init.d/gpon_provision stop': return ''
        if command == 'cat /proc/hg1_optics':
            return json.dumps({'running': control['running'], 'error': control['error'], 'recovery': {'attempts': 0}})
        if command == 'cat /sys/bus/platform/devices/14000000.flash/program_fault':
            return 'fault: '+control['fault']+'\ncore_ready: 1\ntransport_fault: 0\n'
        if command.startswith('apk info -v '):
            return '\n'.join(['uhttpd-2026.11.05~93b05e0b-r1', 'rpcd-2026.10.04~d99f703e-r1', 'libmbedtls21-3.6.7-r1'])
        if command.startswith('apk query --installed '):
            return json.dumps([{'name': 'gpon-provision', 'version': '1-r14'},
                               {'name': 'luci-app-hg1', 'version': '15' if control['versions'] else '14'}])
        if command == 'ubus -S call hg1 identity_defaults':
            return json.dumps({'schema': 1, 'available': True,
                'values': {'loid_passwd': 'SECRET'} if control['leak_secret'] else {},
                'secrets': {'loid_passwd': True, 'ploam_passwd': False}})
        if command.startswith('test -c /dev/omci-mib '): return ''
        if command == 'cat /proc/cmdline': return 'console=ttyS0,115200 ro root=/dev/mtdblock5'
        if command == 'cat /proc/mtd': return 'synthetic-mtd'
        if command == 'cat /proc/mounts': return 'synthetic-jffs2'
        if command == 'cat /proc/sys/kernel/random/boot_id': return 'current-boot'
        if command.startswith('cat /sys/class/mtd/mtd0/flags '):
            return '\n'.join(['400' if control['writable_boot'] else '0']+['0']*3+['400']*3)
        if command == 'sha256sum /dev/mtd0 /dev/mtd3 /dev/mtd4 /dev/mtd5':
            return '\n'.join([fresh['protected_partitions']['0']+'  /dev/mtd0',
                fresh['protected_partitions']['3']+'  /dev/mtd3', fresh['kernel_partition_sha256']+'  /dev/mtd4',
                ('f'*64 if control['bad_root'] else fresh['rootfs_partition_sha256'])+'  /dev/mtd5'])
        if command.startswith('sha256sum '):
            return '\n'.join(('f'*64 if control['bad_saved'] else sha)+'  /'+name for name,sha in fresh['runtime_files'].items())
        if command == 'cat /sys/class/net/eth0/carrier': return '1'
        if command == 'ubus call hg1 status': return '{"persistent":true}'
        if command == 'uname -r': return '6.18.63'
        if command.startswith("dmesg | grep -E "): return ''
        if command.startswith("dmesg | grep -F "): return 'luna-gpon: MAC reset done'
        raise AssertionError('Unexpected synthetic device command: '+command)
    def verify_boot(client, facts, phase, **kwargs):
        assert kwargs == {'require_unstarted_optics': False}
        return {'boot_id': 'new'}
    parts = ['a' * 64] * 4 + ['5' * 64, '6' * 64, 'b' * 64]
    stopped = []
    metadata_checks=[]
    enabled_installer = SimpleNamespace(
        h=SimpleNamespace(connect=lambda facts: nullcontext(None), verify_boot=verify_boot,
            BOOT={'bootargs':'console=ttyS0,115200 ro'}, WRITABLE=0x400,
            check_parts=lambda text: metadata_checks.append(text),
            has_jffs2=lambda text: text=='synthetic-jffs2'),
        x=SimpleNamespace(facts=fresh), r=SimpleNamespace(run=active_run, nor_hashes=lambda client: parts),
        t=SimpleNamespace(panel=SimpleNamespace(check_inhibit=lambda client: stopped.append(True)),
            board=SimpleNamespace(check_web_ready=lambda client, phase: metadata_checks.append(phase))),
        ready=lambda facts, previous: nullcontext(None))
    controller.quiesce(enabled_installer)
    assert stopped and '/etc/init.d/gpon_provision stop' in live_commands
    assert not any(command.startswith(('uci set', 'uci commit')) for command in live_commands)
    passed('runtime-only optical stop retains enabled startup and never writes UCI')
    control['pending'] = 'pending'
    rejected('quiesce refuses pending user edits', lambda: controller.quiesce(enabled_installer), 'Uncommitted UCI')
    control['pending'] = ''; control['enabled'] = '0'
    rejected('quiesce refuses a changed startup preference', lambda: controller.quiesce(enabled_installer), 'startup preference changed')
    control['enabled'] = '1'; control['changed_digest'] = True; control['hash_reads'] = 0
    rejected('quiesce refuses altered saved configuration', lambda: controller.quiesce(enabled_installer), 'stop changed')
    control['changed_digest'] = False
    control['running'] = 0
    assert controller.modern_quiesced_ready(enabled_installer,None)=='current-boot'
    assert metadata_checks==['synthetic-mtd','nor-diagnostic-before']
    passed('preflight accepts stopped runtime with enabled saved startup and retains NOR/TLS gates')
    control['running'] = 1
    try: controller.modern_quiesced_ready(enabled_installer,None)
    except AssertionError: passed('active optics cannot pass the quiesced update gate')
    else: raise AssertionError('running optics passed preflight')
    capture = controller.PRIVATE / 'synthetic-serial.txt'
    capture.write_text('Upgrade completed\nU-Boot 2011.12.NA-svn198\n')
    result = controller.verify_enabled_boot(enabled_installer, fresh, 'old', parts, capture)
    assert result['status'] == 'PASS' and result['boot']['optical_running']
    assert result['boot']['application_version'] == '15'
    passed('new boot requires active optics, release15, clean NOR and the saved startup preference')
    def assert_refused(name):
        try: controller.verify_enabled_boot(enabled_installer, fresh, 'old', parts, capture)
        except AssertionError: passed(name)
        else: raise AssertionError(name+' accepted invalid state')
    control['fault'] = '1'; assert_refused('installed NOR first fault prevents successful qualification')
    control['fault'] = '0'; control['running'] = 0; assert_refused('stopped optics cannot qualify an enabled startup')
    control['running'] = 1; control['versions'] = False; assert_refused('old application cannot pass the new boot check')
    control['versions'] = True; control['leak_secret'] = True; assert_refused('password-valued default RPC prevents qualification')
    control['leak_secret'] = False
    verified = controller.verify_saved_boot(enabled_installer,None,fresh,'synthetic-active',require_unstarted_optics=False)
    assert verified['optical_stopped'] is False and verified['configured_files_verified']==4
    passed('full saved-boot verifier reports active optics while checking all configuration and payload hashes')
    control['running'] = 0
    verified = controller.verify_saved_boot(enabled_installer,None,fresh,'synthetic-stop',require_unstarted_optics=False)
    assert verified['optical_stopped'] is True
    passed('full saved-boot verifier accepts inhibited runtime with unchanged enabled configuration')
    for field,name in [('writable_boot','writable protected partition is refused'),
                       ('bad_saved','changed saved configuration is refused'),
                       ('bad_root','wrong installed rootfs hash is refused')]:
        control[field]=True
        try: controller.verify_saved_boot(enabled_installer,None,fresh,'synthetic-invalid',require_unstarted_optics=False)
        except AssertionError: passed(name)
        else: raise AssertionError(name+' accepted')
        control[field]=False

    marker.write_text(json.dumps({'status':'saved_by_user','source':'explicit_user_notification'}))
    controller.HERE = args.work_dir
    controller.ARTIFACTS = args.signed_inputs
    original_loader=controller.load_module
    fake_backup=SimpleNamespace()
    controller.load_module=lambda name,path: enabled_installer if name=='completed_receive_installer' else fake_backup
    try:
        loaded,_=controller.helpers()
        loaded.h.verify_boot(None,fresh,'synthetic-bound',require_unstarted_optics=False)
        assert loaded.x.modern_ready(None)=='current-boot'
        passed('helper integration binds the enabled-state verifiers without importing a device helper')
    finally:
        controller.load_module=original_loader

    report = {'status': 'PASS', 'checks': checks, 'check_count': len(checks), 'device_access': False,
              'device_helpers_imported': False, 'scope': 'Actual signed-input controls and synthetic saved-configuration transport; no device backup, serial open, sysupgrade or reboot.'}
    with args.output.open('x') as stream:
        stream.write(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report))


if __name__ == '__main__':
    main()
