#!/usr/bin/env python3
"""Exercise package-retaining factory reset on a private MIPS QEMU overlay."""

import argparse
from pathlib import Path
import re
import shlex
import subprocess
import sys
import time

PORT = (Path(__file__).resolve().parents[1] / 'overlay/tools/tenda-hg1')
sys.path.insert(0, str(PORT))
from qemu_control import VM, inputs, record, save

LEGACY_MARKER = '/overlay/.hg1-factory-reset'
RESET_STATE = '/overlay/.hg1-factory-reset-state'
RESET_READY = RESET_STATE + '/ready'
PENDING = f'{{ test -d {LEGACY_MARKER} || {{ test -d {RESET_STATE} && test ! -e {RESET_READY}; }}; }}'
FIXTURE_NAME = 'hg1-reset-fixture'
FIXTURE_CONFIG = '/etc/config/hg1_reset_fixture'
CONTENT_PATH = '/usr/libexec/hg1-reset-fixture'
RESET_LIBRARY = '/lib/functions/hg1-factory-reset.sh'


def make_fixture(args, version, label):
    files = {
        FIXTURE_CONFIG: (f"config fixture 'main'\n\toption value '{label}'\n", 0o600),
        CONTENT_PATH: (f"#!/bin/sh\nprintf '%s\\n' fixture-{version}\n", 0o755),
        f'/etc/init.d/{FIXTURE_NAME}': (
            '#!/bin/sh /etc/rc.common\nSTART=97\nstart() { return 0; }\n', 0o755),
    }
    defaults = f'/usr/share/hg1/factory-defaults/{FIXTURE_NAME}'
    files[defaults + FIXTURE_CONFIG] = files[FIXTURE_CONFIG]
    files[defaults + '/services'] = (FIXTURE_NAME + '\n', 0o644)
    files[f'/lib/apk/packages/{FIXTURE_NAME}.list'] = (
        '\n'.join(files) + '\n', 0o644)
    root = args.output / ('fixture-payload-' + version)
    apk = args.output / f'{FIXTURE_NAME}-{version}.apk'
    for name, (data, mode) in files.items():
        path = root / name[1:]
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(data)
        path.chmod(mode)
    subprocess.run([args.apk, 'mkpkg', '--sign-key', args.sign_key,
                    '--info', 'name:' + FIXTURE_NAME, '--info', 'version:' + version,
                    '--info', 'arch:mips_mips32', '--info', 'description:Factory reset test fixture',
                    '--files', root, '--output', apk], check=True)
    subprocess.run([args.apk, '--keys-dir', args.keys_dir, 'verify', apk], check=True)
    return apk


def transfer(vm, path, data):
    vm.run('umask 077; : > ' + shlex.quote(path))
    for offset in range(0, len(data), 108):
        chunk = ''.join('\\0%03o' % byte for byte in data[offset:offset+108])
        vm.run(f"printf '%b' '{chunk}' >> {shlex.quote(path)}")


def install(vm, package):
    remote = '/tmp/' + package.name
    transfer(vm, remote, package.read_bytes())
    digest = record(package)['sha256']
    vm.run(f"test \"$(sha256sum {remote} | cut -d' ' -f1)\" = {digest} && "
           f'apk --network=no add {remote} && rm -f {remote}')


def boot(kernel, rootfs, directory, overlay):
    vm = VM(kernel, rootfs, directory, overlay, network=[])
    ready = "grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && pidof uhttpd >/dev/null"
    try:
        vm.boot()
        vm.run(f'for i in $(seq 1 110); do {ready} && break; sleep 1; done; {ready}', timeout=145)
    except BaseException:
        vm.close()
        raise
    return vm


def installed_state(vm):
    output = vm.run("sha256sum /lib/apk/db/installed /lib/apk/db/scripts.tar.gz /lib/apk/db/triggers "
                    "/etc/apk/world; find /lib/modules -type f -name '*.ko' | LC_ALL=C sort | "
                    "xargs sha256sum | sha256sum; /usr/libexec/hg1-reset-fixture | sha256sum")
    hashes = re.findall(r'^([0-9a-f]{64})\s+', output, re.MULTILINE)
    if len(hashes) != 6:
        raise RuntimeError('Could not record APK, module and fixture digests')
    return hashes


def trigger(vm, command):
    vm.serial.sendall((command + '\r').encode())
    deadline = time.monotonic() + 45
    while time.monotonic() < deadline:
        vm.read()
        code = vm.proc.poll()
        if code is not None:
            if code:
                raise RuntimeError(f'Reset exited QEMU with code {code}')
            return
    raise RuntimeError('Factory reset did not request a reboot')


def reset_checkpoint_source(source):
    point = '\trm -rf "$HG1_RESET_DEFAULTS" || return 1\n'
    if source.count(point) != 1:
        raise RuntimeError('Could not instrument the power interruption checkpoint')
    checkpoint = (f'\tcp -a /rom{RESET_LIBRARY} {RESET_LIBRARY} || return 1\n'
                  '\tsync\n\techo HG1_RESET_TEST_CHECKPOINT > /dev/console\n'
                  '\twhile :; do sleep 1; done\n')
    return source.replace(point, point + checkpoint)


def interrupt_reset(kernel, rootfs, directory, overlay, network=()):
    vm = VM(kernel, rootfs, directory, overlay, network=network)
    try:
        deadline = time.monotonic() + 90
        while time.monotonic() < deadline:
            vm.read()
            if b'HG1_RESET_TEST_CHECKPOINT' in vm.output:
                vm.proc.kill()
                vm.proc.wait(timeout=5)
                return
            if vm.proc.poll() is not None:
                break
        raise RuntimeError('Did not reach the power interruption checkpoint')
    finally:
        vm.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('rootfs', 'kernel', 'output', 'apk', 'sign-key', 'keys-dir', 'reset-library'):
        parser.add_argument('--' + name, required=True, type=Path)
    args = parser.parse_args()
    rootfs, overlay, report = inputs(args.kernel, args.output, args.rootfs)
    report['checks'] = []
    fixture_v1 = make_fixture(args, '1-r1', 'factory-old')
    fixture_v2 = make_fixture(args, '2-r1', 'factory-new')
    report['fixtures'] = [record(fixture_v1), record(fixture_v2)]
    vm = None

    def check(label, command=None):
        if command:
            vm.run(command)
        report['checks'].append(label)
        print('PASS', label, flush=True)

    def start(label):
        return boot(args.kernel, rootfs, args.output / label, overlay)

    try:
        vm = start('first')
        check('Management services start with the exact reset-enabled rootfs',
              'test -x /sbin/firstboot && test -x /libexec/hg1-factory-reset && '
              'test -x /usr/sbin/uhttpd && apk info -e tenda-hg1-factory-reset')
        install(vm, fixture_v1)
        check('The target installs the signed optional APK',
              'test "$(/usr/libexec/hg1-reset-fixture)" = fixture-1-r1 && '
              'test "$(uci get hg1_reset_fixture.main.value)" = factory-old')
        install(vm, fixture_v2)
        check('The target replaces it with a later signed version',
              'test "$(/usr/libexec/hg1-reset-fixture)" = fixture-2-r1 && '
              'test "$(uci get hg1_reset_fixture.main.value)" = factory-new')
        vm.run("""set -e
uci set hg1_reset_fixture.main.value=user-edited
uci set gpon.identity.source=manual
uci set gpon.identity.sn=TEST12345678
uci set hg1_services.iptv.enabled=1
uci set network.lan.ipaddr=192.168.1.77
uci commit
printf 'config example\\n' > /etc/config/reset_local
printf 'edited\\n' > /etc/omci-mib.conf
printf 'edited\\n' > /etc/ont/telemetry.conf
printf 'user key\\n' > /etc/dropbear/authorized_keys
sed -i 's/^root:[^:]*:/root:locked-test:/' /etc/shadow
/etc/init.d/hg1-iptv disable
sync""")
        original = installed_state(vm)
        check('A refused reset while APK holds its database lock leaves the settings intact',
              f'! flock -xn /lib/apk/db/lock /sbin/factoryreset -y && '
              f'! {PENDING} && test "$(uci get hg1_reset_fixture.main.value)" = user-edited')
        vm.reboot_to_exit()
        vm.close()
        vm = start('edited')
        check('The edited configuration and installed version persist across a normal reboot',
              'test "$(uci get hg1_reset_fixture.main.value)" = user-edited && '
              'test "$(uci get network.lan.ipaddr)" = 192.168.1.77 && '
              'test "$(/usr/libexec/hg1-reset-fixture)" = fixture-2-r1')
        check('The normal CLI reset prompts and a declined reset changes nothing',
              f'! printf "n\\n" | /sbin/factoryreset && ! {PENDING}')
        trigger(vm, 'ubus call file exec \'{"command":"/sbin/firstboot","params":["-r","-y"]}\'')
        vm.close()
        vm = start('restored')
        check('The LuCI firstboot command restarts and restores the installed package defaults',
              f'! {PENDING} && test "$(/usr/libexec/hg1-reset-fixture)" = fixture-2-r1 && '
              'test "$(uci get hg1_reset_fixture.main.value)" = factory-new && '
              'test -L /etc/rc.d/S97hg1-reset-fixture')
        check('The base restores management and clears user configuration and credentials',
              'test "$(uci get network.lan.ipaddr)" != 192.168.1.77 && '
              'test ! -e /etc/config/reset_local && test ! -e /etc/dropbear/authorized_keys && '
              'test "$(grep ^root: /etc/shadow)" = "$(grep ^root: /rom/etc/shadow)" && '
              'test -n "$(pidof dropbear)" && test -n "$(pidof uhttpd)"')
        check('GPON identity, IPTV, OMCI, telemetry and IPTV service startup revert to defaults',
              'test "$(uci get gpon.identity.source)" = factory && '
              'test -z "$(uci get gpon.identity.sn)" && '
              'test "$(uci get hg1_services.iptv.enabled)" = 0 && '
              'cmp /rom/etc/omci-mib.conf /etc/omci-mib.conf && '
              'cmp /rom/etc/ont/telemetry.conf /etc/ont/telemetry.conf && '
              'test -L /etc/rc.d/S99hg1-iptv')
        if installed_state(vm) != original:
            raise RuntimeError('The APK database, requested package list or installed module files changed')
        check('The APK database, world file, module payloads and optional executable are byte identical')

        # Interrupt after applying the settings and before clearing the
        # persistent reset marker. This instrumentation exists only in QEMU.
        transfer(vm, RESET_LIBRARY, reset_checkpoint_source(args.reset_library.read_text()).encode())
        vm.run('uci set hg1_reset_fixture.main.value=interrupted; uci commit hg1_reset_fixture; '
               f'/sbin/jffs2reset -y && {PENDING}')
        vm.reboot_to_exit()
        vm.close()
        vm = None
        interrupt_reset(args.kernel, rootfs, args.output / 'interrupted', overlay)
        vm = start('resumed')
        check('A power interruption during reset resumes with the marker and restores the optional settings',
              f'! {PENDING} && cmp /rom{RESET_LIBRARY} {RESET_LIBRARY} && '
              'test "$(uci get hg1_reset_fixture.main.value)" = factory-new')
        if installed_state(vm) != original:
            raise RuntimeError('The interrupted reset changed recorded package files')
        check('The retry preserves the byte-identical package and kernel-module state')

        vm.run(f'apk --network=no del {FIXTURE_NAME} && ! apk info -e {FIXTURE_NAME}')
        vm.run('uci set network.lan.ipaddr=192.168.1.78; uci commit network')
        trigger(vm, 'ACTION=released SEEN=6 /bin/sh /etc/rc.button/reset')
        vm.close()
        vm = start('button')
        check('The reset button follows the same path and leaves removed packages absent',
              f'! {PENDING} && ! apk info -e {FIXTURE_NAME} && '
              f'test ! -e {FIXTURE_CONFIG} && test ! -e {CONTENT_PATH} && '
              'test "$(uci get network.lan.ipaddr)" != 192.168.1.78')
        vm.reboot_to_exit()
        report['status'] = 'PASS'
        report['package_retention_supported'] = True
        report['checkpoint_injected_into_disposable_overlay_only'] = True
    except BaseException as error:
        report['status'] = 'FAIL'
        report['error'] = str(error)
        raise
    finally:
        if vm is not None:
            vm.close()
        save(args.output / 'factory-reset.json', report)


if __name__ == '__main__':
    main()
