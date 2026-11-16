from pathlib import Path
import sys, os, socket, subprocess, json, shutil, resource, datetime
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
B = Path('/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware')
L = Path('/home/anyelo/hg1-aes-rekey-recovery-20261116')
E = Path('/mnt/e/ONT/hg1-aes-rekey-recovery-20261116')
W = Path('/home/anyelo/hg1-work-cache/aes-recovery-ui-20261116')
sys.path.insert(0, str(B/'tools/tenda-hg1'))
from qemu_control import VM, inputs, save
kernel = Path('/home/anyelo/hg1-qc-vlan-build2/linux/vmlinux')
rootfs, overlay, report = inputs(kernel, W)
(W/'tmp').mkdir()
with socket.socket() as reserve:
    reserve.bind(('127.0.0.1', 0)); port = reserve.getsockname()[1]
vm = process = None
try:
    vm = VM(kernel, rootfs, W/'boot', overlay, http_port=port); vm.boot()
    vm.run("for i in $(seq 1 100); do grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && pidof uhttpd >/dev/null && ubus list hg1 2>/dev/null | grep -qx hg1 && break; sleep 1; done; grep -q '^/dev/mtdblock0 /overlay jffs2 rw' /proc/mounts && pidof uhttpd >/dev/null && ubus list hg1 2>/dev/null | grep -qx hg1", timeout=130)
    tool = json.loads((E/'browser-toolchain.json').read_text())
    env = dict(os.environ, HG1_PLAYWRIGHT_MODULE=tool['package_dir'],
        HG1_BROWSER='/home/anyelo/hg1-work-cache/recovery-browser-20261116/browsers/chromium_headless_shell-1194/chrome-linux/headless_shell',
        HG1_LUCI_URL='https://127.0.0.1:'+str(port), HG1_LUCI_OUTPUT=str(W), TMPDIR=str(W/'tmp'))
    with (W/'browser.log').open('wb') as log:
        process = subprocess.Popen([tool['node'], str(L/'recovery_browser.js')], env=env, stdout=log, stderr=subprocess.STDOUT)
        import time
        deadline = time.monotonic()+600
        while process.poll() is None:
            vm.read()
            if time.monotonic()>deadline: raise RuntimeError('Browser observation deadline; inspect same process')
    report['browser'] = json.loads((W/'browser.json').read_text())
    if process.returncode or report['browser']['status'] != 'PASS': raise RuntimeError('See browser.json and browser.log')
    vm.run('set -e; test "$(uci get gpon.optical.recovery)" = manual; sync')
    vm.reboot_to_exit(); vm.close(); vm = None
    vm = VM(kernel, rootfs, W/'reboot', overlay, http_port=port); vm.boot()
    vm.run('set -e; test "$(uci get gpon.optical.recovery)" = manual')
    report['policy_survives_orderly_reboot'] = True
    vm.reboot_to_exit()
    for folder in (W/'boot', W/'reboot'):
        text=(folder/'console.log').read_bytes()
        assert not any(bad in text for bad in [b'Kernel panic', b'Out of memory:', b'oom-kill:'])
    report['status'] = 'PASS'
except BaseException as error:
    report['status'] = 'FAIL'; report['error'] = str(error); raise
finally:
    if process and process.poll() is None:
        process.terminate(); process.wait(timeout=10)
    if vm: vm.close()
    report['finished_at_utc'] = datetime.datetime.now(datetime.timezone.utc).isoformat()
    save(W/'qemu-recovery-ui.json', report)
    dest=E/'browser'; dest.mkdir(exist_ok=True)
    for p in W.iterdir():
        if p.is_file() and p.suffix in ['.json', '.log', '.png']: shutil.copyfile(p, dest/p.name)
print(json.dumps(report, indent=2))
