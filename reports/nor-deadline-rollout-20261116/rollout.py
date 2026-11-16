#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Prepare the exact fresh-status NOR candidate with fresh saved-configuration facts.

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
SOURCE = '544424242afb4c59a4c35028c83d24578d7dc4be'
QUALIFICATION = '5d3404c8342b3bab188353ae0adee3dded725da0'
EXPECTED = {'bytes': 5284095, 'sha256': 'f8489f34eab004aa0462f50ff5c8714c4a2d5cb904f6ae5c02183b75256af3ab'}
PAYLOADS = {'kernel': '0ef8e5be8ff9c84347150729e4656c70096fe377b79a2fab03c463864cad67ae',
            'root': '7e174f4e33224a102bf761a33599f7d70ee96a9e68de6052f5641928fcd0c1c8'}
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
        raise ValueError('The image is not the qualified fresh-status NOR candidate')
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
    installer.h.verify_boot = lambda client, facts, stage, **kwargs: verify_saved_boot(installer, client, facts, stage, **kwargs)
    installer.x.modern_ready = lambda client: modern_quiesced_ready(installer, client)
    installer.verify = lambda facts, previous, before, capture: verify_enabled_boot(installer, facts, previous, before, capture)
    return installer, backup


def fresh_facts(installer, client):
    facts = read(PREVIOUS / 'installed-private.json')['facts']
    previous = read(PREVIOUS / 'started-private.json')
    previous_parts = previous['expected_new_slots']
    if (previous['image']['sha256'] != 'b76c3df5d1c17be5b4c061e4386b7c3c6b41218c2b710e13fed809d624fecb8c'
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
        if not (PRIVATE / 'quiesced-private.json').is_file():
            raise ValueError('Optical quiesce record is required before snapshot')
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


def verify_saved_boot(installer, client, facts, stage, *, require_unstarted_optics=True):
    """Retain the original boot verifier's gates with enabled saved startup.

    Runtime stop is checked independently by preflight; the post-update caller
    requires running optics. Report the observed state without changing UCI.
    """
    h = installer.h
    run = lambda command, timeout=30: installer.r.run(client, command, timeout=timeout)
    cmdline = run('cat /proc/cmdline').split()
    assert all(arg in cmdline for arg in h.BOOT['bootargs'].split())
    assert not any(arg.startswith(('init=', 'rdinit=')) for arg in cmdline)
    assert h.has_jffs2(run('cat /proc/mounts'))
    h.check_parts(run('cat /proc/mtd'))
    flag_paths = ' '.join('/sys/class/mtd/mtd%d/flags' % index for index in range(7))
    flags = [int(flag, 16) for flag in run('cat ' + flag_paths).splitlines()]
    assert len(flags) == 7 and not any(value & h.WRITABLE for value in flags[:4])
    assert all(value & h.WRITABLE for value in flags[4:])
    paths = ' '.join(shlex.quote('/' + name) for name in facts['runtime_files'])
    saved = {name.lstrip('/'): sha for sha, name in
             (line.split(None, 1) for line in run('sha256sum ' + paths).splitlines())}
    assert saved == facts['runtime_files']
    hashed = {name: sha for sha, name in (line.split() for line in
              run('sha256sum /dev/mtd0 /dev/mtd3 /dev/mtd4 /dev/mtd5', timeout=75).splitlines())}
    assert hashed == {'/dev/mtd0': facts['protected_partitions']['0'],
                      '/dev/mtd3': facts['protected_partitions']['3'],
                      '/dev/mtd4': facts['kernel_partition_sha256'],
                      '/dev/mtd5': facts['rootfs_partition_sha256']}
    assert run('uci -q get gpon.optical.enabled').strip() == '1'
    optical = json.loads(run('cat /proc/hg1_optics'))
    assert optical['running'] in (0, 1) and optical['error'] == 0
    if optical['running'] == 0:
        installer.t.panel.check_inhibit(client)
    if require_unstarted_optics:
        assert optical['attempted'] == 0
    assert run('cat /sys/class/net/eth0/carrier').strip() == '1'
    status = json.loads(run('ubus call hg1 status'))
    assert status['persistent'] is True
    assert '6.18.63' in run('uname -r')
    assert not run("dmesg | grep -E 'Kernel panic|Oops:|Out of memory:|oom-kill:' || true").strip()
    installer.t.board.check_web_ready(client, stage)
    boot = run('cat /proc/sys/kernel/random/boot_id').strip()
    reset = bool(run("dmesg | grep -F 'luna-gpon: MAC reset done' || true").strip())
    return {'boot_id': boot, 'persistent_jffs2': True, 'configured_files_verified': len(saved),
            'luci_https': True, 'wired_carrier': True, 'optical_stopped': optical['running'] == 0,
            'factory_calibration_matches': True, 'original_uboot_binary_matches': True,
            'kernel_and_rootfs_partition_hashes_match': True, 'gpon_mac_reset_seen': reset}


def modern_quiesced_ready(installer, client):
    cmdline = installer.r.run(client, 'cat /proc/cmdline').split()
    assert all(item in cmdline for item in installer.h.BOOT['bootargs'].split())
    assert not any(item.startswith(('init=', 'rdinit=')) for item in cmdline)
    installer.h.check_parts(installer.r.run(client, 'cat /proc/mtd'))
    assert installer.h.has_jffs2(installer.r.run(client, 'cat /proc/mounts'))
    assert installer.r.run(client, 'uci -q get gpon.optical.enabled').strip() == '1'
    optical = json.loads(installer.r.run(client, 'cat /proc/hg1_optics'))
    assert optical['running'] == optical['error'] == 0
    installer.t.panel.check_inhibit(client)
    installer.t.board.check_web_ready(client, 'nor-diagnostic-before')
    return installer.r.run(client, 'cat /proc/sys/kernel/random/boot_id').strip()


def quiesce(installer):
    with installer.h.connect(installer.x.facts) as client:
        if installer.r.run(client, 'uci -q changes').strip():
            raise ValueError('Uncommitted UCI changes remain')
        enabled = installer.r.run(client, 'uci -q get gpon.optical.enabled').strip()
        if enabled != '1':
            raise ValueError('The saved optical startup preference changed')
        digest_before = installer.r.run(client, 'sha256sum /etc/config/gpon').split()[0]
        state = json.loads(installer.r.run(client, 'cat /proc/hg1_optics'))
        if state.get('running') == 1:
            installer.r.run(client, '/etc/init.d/gpon_provision stop', timeout=100)
        installer.t.panel.check_inhibit(client)
        if installer.r.run(client, 'sha256sum /etc/config/gpon').split()[0] != digest_before:
            raise ValueError('Optical stop changed the saved configuration')
        write(PRIVATE / 'quiesced-private.json', {'status': 'PASS', 'enabled': enabled,
              'configuration_sha256': digest_before, 'runtime_only_stop': True})


def verify_enabled_boot(installer, expected_facts, previous, before, capture):
    with installer.ready(expected_facts, previous) as client:
        new = installer.h.verify_boot(client, expected_facts, 'nor-diagnostic-installed',
                                      require_unstarted_optics=False)
        nor = installer.r.nor_hashes(client)
        assert nor[:4] == before[:4]
        assert nor[4] == expected_facts['kernel_partition_sha256']
        assert nor[5] == expected_facts['rootfs_partition_sha256']
        assert not installer.r.run(client, 'uci -q changes').strip()
        assert installer.r.run(client, 'uci -q get gpon.optical.enabled').strip() == '1'
        runtime = json.loads(installer.r.run(client, 'cat /proc/hg1_optics'))
        assert runtime.get('running') == 1 and runtime.get('error') == 0
        assert runtime.get('recovery', {}).get('attempts') == 0
        fault_text = installer.r.run(client,
            'cat /sys/bus/platform/devices/14000000.flash/program_fault')
        fault = dict(line.split(': ', 1) for line in fault_text.splitlines())
        write(PRIVATE / 'installed-nor-diagnostic.json', fault)
        assert fault.get('fault') == '0' and fault.get('core_ready') == '1'
        assert fault.get('transport_fault') == '0'
        packages = installer.r.run(client,
            "apk info -v | grep -E '^(uhttpd|rpcd|libmbedtls21)-[0-9]'").splitlines()
        assert set(packages) == {'uhttpd-2026.11.05~93b05e0b-r1',
            'rpcd-2026.10.04~d99f703e-r1', 'libmbedtls21-3.6.7-r1'}
        updated = json.loads(installer.r.run(client,
            'apk query --installed --fields name,version --format json gpon-provision luci-app-hg1'))
        assert {v['name']: v['version'] for v in updated} == {'gpon-provision': '1-r14', 'luci-app-hg1': '14'}
        defaults = json.loads(installer.r.run(client, 'ubus -S call hg1 identity_defaults'))
        assert defaults.get('schema') == 1 and defaults.get('available') is True
        assert set(defaults.get('secrets', {})) == {'ploam_passwd', 'loid_passwd'}
        assert all(type(v) is bool for v in defaults['secrets'].values())
        assert not {'ploam_passwd', 'loid_passwd'} & set(defaults.get('values', {}))
        installer.r.run(client, 'test -c /dev/omci-mib && omci-mib get 7 0 2 | grep -q "^source=MIB scalar length=1"')
        new.update(omci_mib_cli_reads_native_attribute=True, optical_running=True,
                   optical_error=0, optical_recovery_attempts=0, nor_first_fault=0,
                   identity_defaults_read_only_rpc_available=True, application_version='14')
    serial = capture.read_text(errors='replace')
    assert 'Upgrade completed' in serial and 'U-Boot 2011.12.NA-svn198' in serial
    assert 'upgrade failed' not in serial.lower() and 'Kernel panic' not in serial
    assert 'Busy inodes after unmount' not in serial and 'on /overlay failed: Resource busy' not in serial
    new.pop('boot_id')
    return dict(status='PASS', method='sysupgrade with saved enabled optical startup',
        bootloader_and_factory_prefix_sha256_match=True, exact_firmware_partitions=True,
        rootfs_data_full_hash_matches_previous=(nor[6] == before[6]),
        original_uboot_seen_on_serial=True, linux_version_verified_over_pinned_ssh=True,
        packages=packages, boot=new)


def main():
    global HERE, PRIVATE, SIGNED, PREVIOUS, ARTIFACTS
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('verify-local', 'quiesce', 'backup', 'preflight', 'install'))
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
    if args.action == 'quiesce':
        quiesce(installer)
    elif args.action == 'backup':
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
