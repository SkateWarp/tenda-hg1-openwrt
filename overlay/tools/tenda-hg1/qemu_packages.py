#!/usr/bin/env python3
"""Test signed APK upgrades and LuCI upload on the real HG1 userspace in QEMU."""
import argparse
import functools
import http.server
import json
import os
from pathlib import Path
import shutil
import socket
import subprocess as sp
import threading
import tarfile
import time

from qemu_control import ROOT, VM, inputs, record, save

PACKAGES = [('gpon-provision', '1-r3', '1-r4'), ('luci-app-hg1', '6', '7')]


def version_check(name, version):
    return f'''test "$(apk query --installed --fields version --format json {name} | jsonfilter -e '@[0].version')" = {version}'''


def test(args):
    rootfs, overlay, report = inputs(args.kernel, args.output)
    directory = args.output / 'packages'
    directory.mkdir()
    current = []
    for name, old, new in PACKAGES:
        previous = args.previous / (name + '-' + old + '.apk')
        latest = ROOT / 'bin/packages/mips_mips32/base' / (name + '-' + new + '.apk')
        for source in (previous, latest):
            shutil.copyfile(source, directory/source.name)
        current.append(str(directory/latest.name))
    unsigned = directory / 'unsigned.apk'
    shutil.copyfile(current[0], unsigned)
    sp.run([str(ROOT/'staging_dir/host/bin/apk'), 'adbsign', '--reset-signatures', str(unsigned)], check=True)
    report['packages'] = {p.name: record(p) for p in directory.glob('*.apk')}
    # QEMU's TCP chardev guest-forward is one connection. Transfer all fixture
    # inputs together; the actual upgrades use LuCI's separate upload endpoint.
    archive = directory/'previous.tar'
    with tarfile.open(archive, 'w') as tar:
        for name, old, new in PACKAGES:
            p = directory/(name+'-'+old+'.apk')
            tar.add(p, arcname=p.name)
        tar.add(unsigned, arcname='unsigned.apk')
    handler = functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(directory))
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    with socket.socket() as reserve:
        reserve.bind(('127.0.0.1', 0))
        port = reserve.getsockname()[1]
    vm = process = None
    network = ['-netdev', 'user,id=lan,restrict=on,net=192.168.1.0/24,'
               f'hostfwd=tcp:127.0.0.1:{port}-192.168.1.12:443,'
               f'guestfwd=tcp:192.168.1.4:80-tcp:127.0.0.1:{server.server_port}',
               '-device', 'virtio-net-pci,netdev=lan,mac=52:54:00:12:34:01,romfile=']
    expected = '''test "$(uci get network.lan.ipaddr)" = 192.168.1.12 &&
 test "$(uci get network.wan.proto)" = pppoe &&
 test "$(uci get network.wan.username)" = synthetic-package-user &&
 test "$(uci get network.wan.password)" = synthetic-package-password &&
 test "$(uci get network.wan.device)" = gpon0.30 &&
 test "$(uci get hg1.main.mode)" = router &&
 test "$(uci get hg1.main.omci_policy)" = auto &&
 test "$(uci get hg1.main.omci_endpoint)" = 11 &&
 test "$(uci get hg1.test_vlan.new_vid)" = 200 &&
 test "$(uci get gpon.identity.sn)" = TEST01234567 &&
 test "$(uci get gpon.optical.enabled)" = 0 &&
 test "$(uci get uhttpd.main.max_requests)" = 1 &&
 test "$(uci get luci.main.pollinterval)" = 20'''
    try:
        vm = VM(args.kernel, rootfs, args.output/'boot', overlay, network=network)
        vm.boot()
        vm.run("for i in $(seq 1 100); do grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && pidof uhttpd >/dev/null && pidof rpcd >/dev/null && break; sleep 1; done; grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && pidof uhttpd >/dev/null && pidof rpcd >/dev/null", timeout=130)
        vm.run('apk --version; df -k /overlay')
        vm.run('mkdir /tmp/hg1-prior && wget -T 15 http://192.168.1.4/previous.tar -O /tmp/previous.tar && tar -xf /tmp/previous.tar -C /tmp/hg1-prior && rm /tmp/previous.tar')
        # Recreate the already released package versions before changing settings.
        # Resolve the prior UI and backend together: the current UI requires
        # the current backend, so downgrading only that backend must fail.
        previous_paths = [' /tmp/hg1-prior/' + name + '-' + old + '.apk'
                          for name, old, new in PACKAGES]
        vm.run('apk add --no-network' + ''.join(previous_paths), timeout=120)
        for name, old, new in PACKAGES:
            vm.run(version_check(name, old))
        vm.run('''ip link add gpon0 type dummy; ip link set gpon0 up
uci -q rename 'network.@device[0]=hg1_bridge'
uci set network.lan.ipaddr=192.168.1.12
uci set network.wan.proto=pppoe
uci set network.wan.device=gpon0.30
uci set network.wan.username=synthetic-package-user
uci set network.wan.password=synthetic-package-password
uci set hg1.main.mode=router
uci set hg1.main.omci_policy=auto
uci set hg1.main.omci_endpoint=11
uci set hg1.test_vlan=vlan_rule
uci set hg1.test_vlan.enabled=0
uci set hg1.test_vlan.new_vid=200
uci set gpon.identity.sn=TEST01234567
uci set gpon.optical=optical
uci set gpon.optical.enabled=0
uci set uhttpd.main.max_requests=1
uci set luci.main.pollinterval=20
uci commit
printf 'tenda,hg1\\n' > /tmp/sysinfo/board_name''')
        vm.run(expected)
        vm.run('if apk add --no-network /tmp/hg1-prior/unsigned.apk > /tmp/rejection 2>&1; then cat /tmp/rejection; exit 1; fi; cat /tmp/rejection; grep -qi untrusted /tmp/rejection && rm -r /tmp/hg1-prior')
        report['unsigned_package_rejected'] = True
        vm.run(version_check(PACKAGES[0][0], PACKAGES[0][1]))
        env = dict(os.environ, HG1_PLAYWRIGHT_MODULE=str(args.playwright), HG1_BROWSER=str(args.browser),
                   HG1_LUCI_URL='https://127.0.0.1:'+str(port), HG1_PACKAGE_FILES=json.dumps(current),
                   HG1_PACKAGE_OUTPUT=str(args.output))
        with (args.output/'browser.log').open('w') as log:
            process = sp.Popen([str(args.node), str(Path(__file__).with_name('qemu_packages_browser.js'))],
                              env=env, stdout=log, stderr=sp.STDOUT)
            deadline = time.monotonic() + 600
            while process.poll() is None:
                vm.read()
                if time.monotonic() > deadline:
                    raise RuntimeError('Package browser test timed out')
        report['browser'] = json.loads((args.output/'browser-packages.json').read_text())
        if process.returncode or report['browser']['status'] != 'PASS':
            raise RuntimeError('Package browser failed; see browser-packages.json')
        vm.run(expected)
        for name, old, new in PACKAGES:
            vm.run(version_check(name, new))
        vm.run('for file in /etc/init.d/gpon_wan_auto /etc/init.d/gpon_vlan_watch /etc/init.d/gpon_capture /usr/sbin/gpon-wan-discover; do test ! -e "$file" || exit 1; done')
        report['legacy_services_not_reintroduced'] = True
        report['upgraded_packages_preserve_configuration'] = True
        vm.run('df -k /overlay; cat /proc/meminfo')
        vm.reboot_to_exit()
        vm.close()
        vm = VM(args.kernel, rootfs, args.output/'reboot', overlay, network=network)
        vm.boot()
        vm.run('for i in $(seq 1 100); do pidof uhttpd >/dev/null && pidof rpcd >/dev/null && break; sleep 1; done; pidof uhttpd >/dev/null && pidof rpcd >/dev/null', timeout=130)
        vm.run(expected)
        for name, old, new in PACKAGES:
            vm.run(version_check(name, new))
        report['packages_and_settings_survive_reboot'] = True
        vm.reboot_to_exit()
        if any(s in vm.output for s in (b'Kernel panic', b'Out of memory:', b'oom-kill:')):
            raise RuntimeError('Kernel fault or OOM during package test')
        report['status'] = 'PASS'
    except BaseException as error:
        report['status'] = 'FAIL'
        report['error'] = str(error)
        raise
    finally:
        if process and process.poll() is None:
            process.terminate()
            process.wait(timeout=10)
        if vm:
            vm.close()
        server.shutdown()
        server.server_close()
        save(args.output/'qemu-packages.json', report)
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('kernel', 'output', 'previous', 'node', 'playwright', 'browser'):
        parser.add_argument('--'+name, type=Path, required=True)
    args = parser.parse_args()
    for name in vars(args):
        setattr(args, name, getattr(args, name).resolve())
    test(args)
