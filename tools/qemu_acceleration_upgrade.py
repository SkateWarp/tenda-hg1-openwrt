"""Qualify the signed forwarding-policy and LuCI upgrades on a fresh MIPS guest."""
import argparse
import functools
import http.server
import json
import shlex
import shutil
import subprocess
import tempfile
import threading
from pathlib import Path

from qemu_ethernet_base import VM, free_port, inputs, record, save
from qemu_iptv_package import attach_optical_fixture


def stock_versions(vm, policy, luci):
    for name, version in [('tenda-hg1-port-policy', policy), ('luci-app-hg1', luci)]:
        vm.run(f'apk list --installed --manifest {name} | grep -Fx "{name} {version}"')


def upgrade(args):
    root, overlay, report = inputs(args.kernel, args.output, args.rootfs, 0x1a0000)
    index = json.loads((args.previous_feed/'package-feed.json').read_text())
    if report['rootfs']['sha256'] != index['rootfs']['sha256']:
        raise ValueError('The previous feed was built for another SquashFS.')
    report.update(checks=[], packages={})
    vm = None
    share = tempfile.TemporaryDirectory()
    public = Path(share.name)
    (public/'previous').symlink_to(args.previous_feed.resolve(), target_is_directory=True)
    updates = {'luci-app-hg1': 37, 'tenda-hg1-port-policy': 20}
    proof_path = args.packages.parent / 'package-proof.json'
    proof = json.loads(proof_path.read_text()) if proof_path.is_file() else None
    for pkg, version in updates.items():
        name = f'{pkg}-{version}.apk'
        source = args.packages / name
        shutil.copyfile(source, public/name)
        actual = record(public / name)
        if proof is not None:
            expected = proof['updated'][pkg]
            if actual != {field: expected[field] for field in ('bytes', 'sha256')}:
                raise ValueError('Signed APK differs from release proof: ' + name)
        report['packages'][name] = actual
    if proof is not None:
        report['release_proof_sha256'] = record(proof_path)['sha256']
    server = http.server.ThreadingHTTPServer(('127.0.0.1', 0),
        functools.partial(http.server.SimpleHTTPRequestHandler, directory=str(public)))
    threading.Thread(target=server.serve_forever, daemon=True).start()
    port = free_port()
    network = ['-netdev', 'user,id=lan,restrict=on,net=192.168.1.0/24,'
               f'hostfwd=tcp:127.0.0.1:{port}-192.168.1.12:443,'
               f'guestfwd=tcp:192.168.1.4:80-cmd:nc 127.0.0.1 {server.server_port}',
               '-device', 'virtio-net-pci,netdev=lan,mac=52:54:00:12:34:01,romfile=',
               '-netdev', 'user,id=optical,restrict=on,net=198.18.100.0/24',
               '-device', 'virtio-net-pci,netdev=optical,mac=52:54:00:12:34:02,romfile=']
    def passed(message):
        report['checks'].append(message)
        save(args.output / 'result.json', report)
        print(message, flush=True)
    def start(label):
        vm = VM(args.kernel, root, args.output / label, overlay, network=network)
        try:
            vm.boot()
            ready = 'pidof uhttpd >/dev/null && pidof rpcd >/dev/null && grep -q jffs2 /proc/mounts'
            vm.run(f'for i in $(seq 1 100); do {ready} && break; sleep 1; done; {ready}', timeout=130)
            return vm
        except BaseException:
            vm.close()
            raise
    def install(pkg):
        name = f'{pkg}-{updates[pkg]}.apk'
        digest = report['packages'][name]['sha256']
        vm.run(f'wget -q -O /tmp/{name} http://192.168.1.4/{name} && echo "{digest}  /tmp/{name}" | sha256sum -c - && apk verify /tmp/{name}')
        vm.run(f'apk --network=no add /tmp/{name} && rm /tmp/{name}',timeout=180)
    def rpc(expression, expected):
        cmd = 'ubus call hg1 overview > /tmp/overview.json && test "$(jsonfilter -i /tmp/overview.json -e '+shlex.quote(expression)+')" = '+shlex.quote(expected)
        vm.run(cmd)
    def browser(phase):
        tool = Path(__file__).with_name('qemu_acceleration_view.js')
        result = subprocess.run([str(args.node),str(tool),str(args.playwright),str(args.browser),
                                 str(port),phase], text=True,stdout=subprocess.PIPE,timeout=150,check=True)
        report.setdefault('browser', {})[phase] = json.loads(result.stdout)
    try:
        vm = start('install')
        vm.run('test -x /rom/usr/sbin/hg1-network && apk list --installed --manifest tenda-hg1-port-policy | grep -Fx "tenda-hg1-port-policy 19"')
        vm.run('echo http://192.168.1.4/previous/packages.adb > /tmp/test-repo && apk --repositories-file /tmp/test-repo --no-cache add luci-app-hg1=36',timeout=240)
        stock_versions(vm, 19, 36)
        passed('The base contains policy 19 and the signed previous feed installs LuCI 36.')
        attach_optical_fixture(vm)
        vm.run("uci set hg1.main.mode=router && uci set hg1.main.omci_policy=auto && uci set hg1.main.omci_endpoint=329 && uci set hg1.main.acceleration=hardware && uci commit hg1 && uci set network.wan.device=gpon0.20 && uci set network.wan.proto=dhcp && uci commit network")
        vm.run('hg1-network apply',timeout=200)
        vm.run('sha256sum /etc/config/hg1 /etc/config/network /etc/config/gpon > /tmp/profile.sum')
        vm.run('test -s /var/run/hg1-network-status.json && ! grep -q acceleration_requested /var/run/hg1-network-status.json')
        install('luci-app-hg1')
        stock_versions(vm, 19, 37)
        vm.run('sha256sum -c /tmp/profile.sum')
        browser('legacy-policy')
        passed('LuCI 37 displays the saved selection and the actual firewall policy from a policy 19 receipt.')
        install('tenda-hg1-port-policy')
        stock_versions(vm, 20, 37)
        vm.run('sha256sum -c /tmp/profile.sum')
        vm.run('hg1-network apply',timeout=200)
        vm.run('hg1-network status >/tmp/acceleration && grep -Fxq acceleration_requested=hardware /tmp/acceleration && grep -Fxq hardware_fallback=omci /tmp/acceleration && grep -Fxq flow_offloading=1 /tmp/acceleration && grep -Fxq flow_offloading_hw=0 /tmp/acceleration && grep -Fxq asic_traffic=unverified /tmp/acceleration')
        for key,value in [('acceleration_requested','hardware'),('hardware_fallback','omci'),('software_offload','1'),('hardware_offload','0')]:
            rpc('@.policy.'+key,value)
        vm.run("test \"$(uci get 'firewall.@defaults[0].flow_offloading')\" = 1 && test \"$(uci get 'firewall.@defaults[0].flow_offloading_hw')\" = 0")
        browser('current-policy')
        passed('CLI, ubus, firewall defaults and authenticated LuCI agree on the requested hardware and applied software policy.')
        vm.run('sha256sum -c /tmp/profile.sum && sync')
        vm.reboot_to_exit()
        vm.close()
        vm = start('reboot')
        stock_versions(vm, 20, 37)
        vm.run('test "$(uci get hg1.main.acceleration)" = hardware && test "$(uci get hg1.main.omci_policy)" = auto && test "$(uci get network.wan.device)" = gpon0.20')
        passed('The upgraded APKs and saved settings survived a JFFS2 reboot.')
        report['status'] = 'PASS'
    except BaseException as error:
        report.update(status='FAIL',error=str(error))
        raise
    finally:
        if vm:
            vm.close()
        server.shutdown()
        server.server_close()
        share.cleanup()
        save(args.output / 'result.json', report)


if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    for option in ['kernel','rootfs','previous-feed','packages','output','node','playwright','browser']:
        parser.add_argument('--'+option,type=Path,required=True)
    upgrade(parser.parse_args())
