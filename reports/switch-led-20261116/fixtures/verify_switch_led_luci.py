"""Check saved LED settings in the exact candidate, with labeled Malta fixtures."""
from pathlib import Path
import argparse
import hashlib
import json
import os
import resource
import socket
import subprocess
import sys
import tempfile
import time

resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--artifacts', type=Path, required=True)
parser.add_argument('--work', type=Path, required=True)
args = parser.parse_args()
B = Path('/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware')
K = Path('/home/anyelo/hg1-qc-vlan-build2/linux/vmlinux')
L = Path(__file__).resolve().parent
assert hashlib.sha256(K.read_bytes()).hexdigest() == '0d49f42284ea655fa08395db9f6a59812b53c4f33b2f4bce41e6c2f9a5af8f5f'
m = json.loads((args.artifacts / 'build-manifest.json').read_text())
assert m['status'] == 'PASS' and all(m['checks'].values())
rootfs = args.artifacts / 'unsigned-rootfs.bin'
assert hashlib.sha256(rootfs.read_bytes()).hexdigest() == m['artifacts']['rootfs']['sha256']
sys.path.insert(0, str(B / 'tools/tenda-hg1'))
from qemu_control import VM, inputs, save

rootfs, overlay, report = inputs(K, args.work, rootfs)
report['synthetic_led_class'] = True
report['physical_led_tested'] = False
with socket.socket() as reserve:
    reserve.bind(('127.0.0.1', 0))
    port = reserve.getsockname()[1]

environment = dict(os.environ, HG1_LUCI_URL='https://127.0.0.1:' + str(port),
    HG1_PLAYWRIGHT_MODULE='/home/anyelo/.cache/ms-playwright-go/1.50.1/package',
    HG1_BROWSER='/home/anyelo/.local/opt/chrome-linux64/chrome',
    HG1_LED_REPORT=str(args.work / 'browser.json'))
temporary = tempfile.TemporaryDirectory(prefix='led-', dir='/home/anyelo/hg1-work-cache')
environment['TMPDIR'] = temporary.name
fixture = '''set -e
base=/tmp/synthetic-led-class
mkdir -p "$base/lan" "$base/green:power"
for led in lan green:power; do
    printf '1\\n' > "$base/$led/brightness"
    printf '1\\n' > "$base/$led/max_brightness"
done
printf 'none default [switch-link] timer heartbeat default-on netdev\\n' > "$base/lan/trigger"
printf 'none default timer heartbeat [default-on] netdev\\n' > "$base/green:power/trigger"
[ -d /sys/class/leds ]
mount -o bind "$base" /sys/class/leds
'''
wait = '''set -e
for i in $(seq 1 100); do
    grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && pidof uhttpd >/dev/null && pidof rpcd >/dev/null && break
    sleep 1
done
grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts
pidof uhttpd >/dev/null
pidof rpcd >/dev/null
'''
persisted = '''set -e
test "$(uci show system | grep -Ec "^.+=led$")" = 2
test "$(uci get system.@led[0].sysfs)" = lan
test "$(uci get system.@led[0].trigger)" = switch-link
test "$(uci get system.@led[1].sysfs)" = green:power
test "$(uci get system.@led[1].trigger)" = default-on
'''
vm = process = None
try:
    vm = VM(K, rootfs, args.work / 'boot', overlay, http_port=port)
    vm.boot()
    vm.run(wait, timeout=125)
    vm.run(fixture)
    vm.run('set -e; test "$(apk query --installed --fields version --format json luci-app-hg1 | '
           'jsonfilter -e \'@[0].version\')" = 16; '
           'test -r /www/luci-static/resources/view/system/led-trigger/switch-link.js')
    with (args.work / 'browser.log').open('w') as log:
        process = subprocess.Popen(['/home/anyelo/.nvm/versions/node/v22.16.0/bin/node', str(L / 'switch_led_browser.js')],
            env=environment, stdout=log, stderr=subprocess.STDOUT)
        deadline = time.monotonic() + 360
        while process.poll() is None:
            vm.read()
            if time.monotonic() > deadline:
                raise RuntimeError('The LED browser check exceeded its deadline')
    report['browser'] = json.loads((args.work / 'browser.json').read_text())
    assert process.returncode == 0 and report['browser']['status'] == 'PASS', report['browser'].get('error')
    vm.run(persisted)
    vm.reboot_to_exit()
    vm.close()
    vm = VM(K, rootfs, args.work / 'reboot', overlay, http_port=port)
    vm.boot()
    vm.run(wait, timeout=125)
    vm.run(persisted)
    report['settings_persisted_after_reboot'] = True
    vm.reboot_to_exit()
    report['status'] = 'PASS'
except BaseException as error:
    report.update(status='FAIL', error=str(error))
    raise
finally:
    if process and process.poll() is None:
        process.terminate()
        process.wait(timeout=10)
    if vm:
        vm.close()
    temporary.cleanup()
    save(args.work / 'switch-led-luci.json', report)
print(json.dumps(report, indent=2), flush=True)
