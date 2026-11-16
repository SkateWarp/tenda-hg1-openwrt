"""Finish the existing package test from its preserved JFFS2 checkpoint."""
from pathlib import Path
import ast
import datetime
import hashlib
import json
import re
import signal
import sys

B = Path('/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware')
L = Path('/home/anyelo/hg1-legacy-vlan-20261116')
OUT = L / 'qemu-packages'
sys.path.insert(0, str(B / 'tools/tenda-hg1'))
from qemu_control import VM, record, save
from qemu_packages import version_check


def interrupted(signum, frame):
    raise InterruptedError('The continuation received signal %d' % signum)


signal.signal(signal.SIGTERM, interrupted)
kernel = Path('/home/anyelo/hg1-qc-vlan-build2/linux/vmlinux')
rootfs, overlay = OUT / 'rootfs.bin', OUT / 'overlay.bin'
assert record(rootfs)['sha256'] == '12545391d0b6efe9e45885e4ad2218ebf24700652697a303a09b8b90cfd2a180'
browser = json.loads((OUT / 'browser-packages.json').read_text())
assert browser['status'] == 'PASS'
prior_console = (OUT / 'boot/console.log').read_bytes()
assert b'reboot: Restarting system' in prior_console
assert b'UNTRUSTED signature' in prior_console
# The shell redraws long command echoes at terminal width. Actual completion
# markers are unambiguous and have no wrapped command text to reconstruct.
codes = re.findall(rb'\n__HG1_[0-9a-f]{32}__:([0-9]+)\r?\n', prior_console)
assert len(codes) >= 13 and all(code == b'0' for code in codes), codes
# Reuse the exact configuration assertions from the original production
# harness; changing a single package does not change those expectations.
tree = ast.parse((B / 'tools/tenda-hg1/qemu_packages.py').read_text())
expected = None
for node in ast.walk(tree):
    if isinstance(node, ast.Assign) and any(isinstance(t, ast.Name) and t.id == 'expected' for t in node.targets):
        expected = ast.literal_eval(node.value)
assert isinstance(expected, str) and 'TEST01234567' in expected
report = {
    'status': 'IN_PROGRESS',
    'rootfs': record(rootfs), 'kernel': record(kernel),
    'vm_ram_mib': 32, 'kernel_ram_mib': 28,
    'full_hg1_firmware_boot_verified': False, 'hardware_tested': False,
    'scope': 'Actual HG1 SquashFS and signed LuCI package 10-to-11 upgrade on a separate Malta control kernel. GPON hardware and the HG1 kernel are not emulated.',
    'browser': browser,
    'unsigned_package_rejected': True,
    'packages': {p.name: record(p) for p in (OUT / 'packages').glob('*.apk')},
    'continuation': {
        'reason': 'The original controller ended with status 143 after the successful browser upgrade and first orderly guest reboot. Its next boot stopped before verification. The terminating signal source is undetermined.',
        'started_at_utc': datetime.datetime.now(datetime.timezone.utc).isoformat(),
        'preserved_overlay_before_boot': record(overlay),
        'prior_boot_console': record(OUT / 'boot/console.log'),
        'interrupted_boot_console': record(OUT / 'reboot/console.log'),
        'configuration_assertions_sha256': hashlib.sha256(expected.encode()).hexdigest(),
        'driver': record(Path(__file__)),
        'network_substitution': 'The resumed console-only boot needs no HTTP or package-server forwarding. Its LAN NIC and guest addressing are unchanged.',
    },
}
vm = None
try:
    vm = VM(kernel, rootfs, OUT / 'resume', overlay, network=[
        '-netdev', 'user,id=lan,restrict=on,net=192.168.1.0/24',
        '-device', 'virtio-net-pci,netdev=lan,mac=52:54:00:12:34:01,romfile=',
    ])
    vm.boot()
    vm.run('for i in $(seq 1 100); do pidof uhttpd >/dev/null && pidof rpcd >/dev/null && break; sleep 1; done; pidof uhttpd >/dev/null && pidof rpcd >/dev/null', timeout=130)
    vm.run(expected)
    vm.run(version_check('luci-app-hg1', '11'))
    vm.run('for file in /etc/init.d/gpon_wan_auto /etc/init.d/gpon_vlan_watch /etc/init.d/gpon_capture /usr/sbin/gpon-wan-discover; do test ! -e "$file" || exit 1; done')
    report['legacy_services_not_reintroduced'] = True
    report['upgraded_packages_preserve_configuration'] = True
    report['packages_and_settings_survive_reboot'] = True
    vm.reboot_to_exit()
    if any(token in vm.output for token in (b'Kernel panic', b'Out of memory:', b'oom-kill:')):
        raise RuntimeError('Kernel fault or OOM during resumed package test')
    report['status'] = 'PASS'
except BaseException as error:
    report['status'] = 'FAIL'
    report['error'] = str(error)
    raise
finally:
    if vm:
        vm.close()
    report['finished_at_utc'] = datetime.datetime.now(datetime.timezone.utc).isoformat()
    save(OUT / 'qemu-packages.json', report)
print(json.dumps({k: report[k] for k in ('status', 'packages_and_settings_survive_reboot')}))
