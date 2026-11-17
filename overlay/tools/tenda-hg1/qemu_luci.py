#!/usr/bin/env python3
"""Run LuCI in a browser against the actual target userspace under QEMU."""
import argparse
import json
import os
from pathlib import Path
import shlex
import socket
import ssl
import subprocess as sp
import time
import uuid
import urllib.request
import urllib.error

from qemu_control import ROOT, VM, inputs, save


def test(kernel, output, node, playwright, browser, service_fixture=None):
    rootfs, overlay, report = inputs(kernel, output)
    if service_fixture:
        from qemu_control import record
        report['synthetic_service_fixture'] = record(service_fixture)
    vm = process = None
    with socket.socket() as reserve:
        reserve.bind(('127.0.0.1', 0))
        port = reserve.getsockname()[1]
    try:
        vm = VM(kernel, rootfs, output/'boot', overlay, http_port=port)
        vm.boot()
        vm.run("for i in $(seq 1 100); do grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && pidof uhttpd >/dev/null && pidof rpcd >/dev/null && break; sleep 1; done; grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && pidof uhttpd >/dev/null && pidof rpcd >/dev/null", timeout=130)
        vm.run('uci set network.wan.device=gpon0.20; uci commit network')
        vm.run('ubus call hg1 status; cat /proc/meminfo; ps')
        password = 'Hg1-lab-' + uuid.uuid4().hex
        env = dict(os.environ, HG1_LUCI_URL='https://127.0.0.1:'+str(port),
                   HG1_LUCI_PASSWORD='', HG1_LUCI_NEW_PASSWORD=password, HG1_LUCI_OUTPUT=str(output),
                   HG1_PLAYWRIGHT_MODULE=str(playwright), HG1_BROWSER=str(browser))
        if service_fixture:
            env['HG1_SERVICE_FIXTURE'] = str(service_fixture)
        with (output/'browser.log').open('w') as log:
            process = sp.Popen([str(node), str(Path(__file__).with_name('qemu_luci_browser.js'))],
                               env=env, stdout=log, stderr=sp.STDOUT)
            deadline = time.monotonic()+900
            while process.poll() is None:
                vm.read()
                if time.monotonic() > deadline:
                    raise RuntimeError('Browser test deadline exceeded')
            report['browser'] = json.loads((output/'browser.json').read_text())
            if process.returncode or report['browser']['status'] != 'PASS':
                raise RuntimeError('LuCI browser validation failed; see browser.json')
        vm.run('cat /proc/meminfo; logread | tail -n 90')
        persisted = ('test "$(uci get network.wan.proto)" = pppoe && '
                     'test "$(uci get network.wan.device)" = gpon0.20 && '
                     'test "$(uci get network.wan.username)" = hg1-luci-lab && '
                     'test "$(uci get network.wan.password)" = synthetic-luci-only && '
                     'test "$(uci get hg1.main.mode)" = router && '
                     'test "$(uci get hg1.main.omci_policy)" = auto && '
                     'test "$(uci get hg1.main.omci_endpoint)" = 11 && '
                     'test "$(uci get hg1.main.passthrough_endpoint)" = 65535 && '
                     'test "$(uci get network.wan.ipv6)" = 1 && '
                     'test "$(uci get hg1.main.bridge_vlan)" = 400 && '
                     'test "$(uci get hg1_services.voice.vid)" = 40 && '
                     'test "$(uci get hg1_services.voice.route)" = 198.18.41.8/32 && '
                     'test "$(uci get hg1_services.iptv.membership_vid)" = 60 && '
                     'test "$(uci get hg1_services.iptv.data_vid)" = 70 && '
                     'test "$(uci get gpon.identity.sn)" = TEST01234567 && '
                     'test "$(uci get gpon.identity.vendor_id)" = TEST && '
                     'test "$(uci get gpon.identity.hw_ver)" = LabRev1 && '
                     'test "$(uci get gpon.identity.sw_ver1)" = LabImage0 && '
                     'test "$(uci get gpon.identity.sw_ver2)" = LabImage1 && '
                     'test "$(uci get gpon.identity.fake_ok)" = 1 && '
                     'test "$(uci get gpon.identity.loid)" = synthetic-loid && '
                     'test "$(uci get gpon.identity.ploam_mode)" = empty && '
                     "grep -qx 'SN=HG1-LUCI-LAB' /etc/ont/telemetry.conf && "
                     "test \"$(uci get hg1.@vlan_rule[0].outer_vid)\" = 100 && "
                     "test \"$(uci get hg1.@vlan_rule[0].new_vid)\" = 200 && "
                     "test \"$(uci get hg1.@vlan_rule[1].direction)\" = upstream && "
                     "test \"$(uci get hg1.@vlan_rule[1].operation)\" = retag_inner && "
                     "test \"$(uci get hg1.@vlan_rule[1].outer_vid)\" = 500 && "
                     "test \"$(uci get hg1.@vlan_rule[1].new_vid)\" = 20")
        persisted += (' && test "$(uci get hg1.@vlan_rule[0].destination)" = ipv4_multicast'
                      ' && test "$(uci get hg1.@vlan_rule[1].destination)" = ipv6_multicast')
        vm.run(persisted)
        vm.reboot_to_exit()
        if any(s in vm.output for s in (b'Kernel panic', b'Out of memory:', b'oom-kill:')):
            raise RuntimeError('Kernel fault or OOM during LuCI validation')
        vm.close()
        vm = VM(kernel, rootfs, output/'reboot', overlay, http_port=port)
        vm.boot()
        vm.run("for i in $(seq 1 100); do grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && pidof uhttpd >/dev/null && pidof rpcd >/dev/null && break; sleep 1; done; grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && pidof uhttpd >/dev/null && pidof rpcd >/dev/null", timeout=130)
        vm.run(persisted)
        report['luci_configuration_survives_reboot'] = True
        vm.reboot_to_exit()
        if any(s in vm.output for s in (b'Kernel panic', b'Out of memory:', b'oom-kill:')):
            raise RuntimeError('Kernel fault or OOM after the LuCI configuration reboot')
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
        save(output/'qemu-luci.json', report)
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('kernel', 'output', 'node', 'playwright', 'browser'):
        parser.add_argument('--'+name, type=Path, required=True)
    parser.add_argument('--service-fixture', type=Path,
                        help='Synthetic production-formatted service snapshot for an explicitly labelled browser test')
    args = parser.parse_args()
    test(*(getattr(args, n).resolve() for n in ('kernel', 'output', 'node', 'playwright', 'browser')),
         service_fixture=args.service_fixture.resolve() if args.service_fixture else None)
