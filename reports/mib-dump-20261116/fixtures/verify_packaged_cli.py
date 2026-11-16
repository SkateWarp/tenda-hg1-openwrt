"""Exercise the exact candidate's packaged MIPS CLI on the separate Malta kernel."""
from pathlib import Path
import argparse
import hashlib
import json
import re
import resource
import sys

resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--artifacts', required=True, type=Path)
parser.add_argument('--output', required=True, type=Path)
parser.add_argument('--evidence', required=True, type=Path)
args = parser.parse_args()
B = Path('/home/anyelo/hg1-flash-preflight-20261114/l34-session-validation/timeout-investigation/mib-cli-firmware')
kernel = Path('/home/anyelo/hg1-qc-vlan-build2/linux/vmlinux')
assert hashlib.sha256(kernel.read_bytes()).hexdigest() == '0d49f42284ea655fa08395db9f6a59812b53c4f33b2f4bce41e6c2f9a5af8f5f'
manifest = json.loads((args.artifacts / 'build-manifest.json').read_text())
assert manifest['status'] == 'PASS' and manifest['build_complete'] and all(manifest['checks'].values())
rootfs = args.artifacts / 'unsigned-rootfs.bin'
assert hashlib.sha256(rootfs.read_bytes()).hexdigest() == manifest['artifacts']['rootfs']['sha256']
sys.path.insert(0, str(B / 'tools/tenda-hg1'))
import qemu_control as q

checks = []
profile = {}
runtime_status = 'RUNNING'

def profile_digest(output):
    # VM.run includes UART command echo. Never treat its first token as data.
    matches = re.findall(r'(?m)^([0-9a-f]{64})\s+/etc/omci-mib\.conf\r?$', output)
    if len(matches) != 1:
        raise RuntimeError('Expected exactly one actual guest profile digest')
    return matches[0]

class MibVM(q.VM):
    def boot(self, *positional, **keywords):
        super().boot(*positional, **keywords)
        detected = False
        try:
            self.run('set -e; test 1 = 2; :')
        except RuntimeError as error:
            if not str(error).startswith('Guest command failed (1):'):
                raise
            detected = True
        assert detected
        self.run('set -e; ulimit -c 0; test ! -e /dev/omci-mib; '
                 'test "$(apk query --installed --fields version --format json omci-mib | '
                 'jsonfilter -e \'@[0].version\')" = 1-r2; '
                 'omci-mib --help > /tmp/mib-help; grep -Fq "dump [CLASS]" /tmp/mib-help')
        self.run('set -e; if omci-mib dump 0 >/tmp/mib-out 2>/tmp/mib-err; '
                 'then exit 1; else test "$?" = 2; fi; test ! -s /tmp/mib-out; '
                 'grep -Fq "Usage:" /tmp/mib-err')
        self.run('set -e; if omci-mib dump >/tmp/mib-out 2>/tmp/mib-err; '
                 'then exit 1; else test "$?" = 1; fi; '
                 'grep -Eq "^# enumeration=incomplete error=[0-9]+$" /tmp/mib-out; '
                 '! grep -q "enumeration=complete" /tmp/mib-out; '
                 'grep -Fq "Read OMCI MIB:" /tmp/mib-err')
        self.run('set -e; if omci-mib dump 0x100 >/tmp/mib-out 2>/tmp/mib-err; '
                 'then exit 1; else test "$?" = 1; fi; '
                 'grep -Eq "^# enumeration=incomplete error=[0-9]+$" /tmp/mib-out')
        if not profile:
            self.run('set -e; omci-mib create 4048 1; omci-mib set 4048 1 1 1234; '
                     'omci-mib table 4048 1 2 00010203; omci-mib list >/tmp/mib-list; '
                     'grep -Fq "1234" /tmp/mib-list; grep -Fq "00010203" /tmp/mib-list; sync')
            profile['sha256'] = profile_digest(self.run('sha256sum /etc/omci-mib.conf'))
        else:
            actual = profile_digest(self.run('sha256sum /etc/omci-mib.conf'))
            assert actual == profile['sha256']
            self.run('set -e; omci-mib list >/tmp/mib-list; '
                     'grep -Fq "1234" /tmp/mib-list; grep -Fq "00010203" /tmp/mib-list')
        self.run('rm -f /tmp/mib-help /tmp/mib-out /tmp/mib-err /tmp/mib-list')
        checks.append({'boot': len(checks) + 1, 'failure_detection': True,
            'installed_cli': '1-r2', 'dump_usage_present': True,
            'invalid_class_exit_2': True, 'missing_driver_dump_exit_1': True,
            'no_invented_complete_inventory': True, 'hex_filter_supported': True,
            'actual_cli_local_profile_edits': True, 'persistent_profile_sha256': profile['sha256'],
            'kernel_enumeration_emulated': False})

original_inputs = q.inputs
def pinned_inputs(k, directory, rootfs_source=None):
    assert k == kernel and rootfs_source is None
    return original_inputs(k, directory, rootfs)
q.inputs = pinned_inputs
q.VM = MibVM
try:
    q.smoke(kernel, args.output)
    runtime_status = 'PASS'
finally:
    args.evidence.write_text(json.dumps({'status': runtime_status if runtime_status == 'PASS' else 'FAIL',
        'rootfs': manifest['artifacts']['rootfs'],
        'checks': checks, 'scope': 'Exact packaged MIPS userspace on a separate Malta kernel. '
        'No HG1 misc device or GPON hardware is emulated. The matching ioctl and common '
        'model have separate native/MIPS fixture coverage; this run verifies target libc, '
        'packaging, failure paths, CLI edits and ordinary guest persistence.'}, indent=2) + '\n')
