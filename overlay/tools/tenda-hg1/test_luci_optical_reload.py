#!/usr/bin/env python3
"""Check optical settings applied by the real service reload control flow."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'package/utils/gpon-provision/files/gpon_provision.init'


class OpticalReload(unittest.TestCase):
    def run_reload(self, enabled='1', running=1, attempted=1, changed=False,
                   restart_allowed=None, error=0):
        with tempfile.TemporaryDirectory(prefix='hg1-optical-reload-') as temporary:
            root = Path(temporary)
            (root/'params').mkdir()
            (root/'params/hg1_optics').write_text('untouched')
            config = "config optical 'optical'\n option enabled '%s'\n" % enabled
            (root/'gpon').write_text(config)
            (root/'hash').write_text(('changed' if changed else hashlib.sha256(config.encode()).hexdigest())+'\n')
            state = {'running': running, 'attempted': attempted}
            if restart_allowed is not None:
                state.update(restart_allowed=restart_allowed, error=error)
            (root/'runtime').write_text(json.dumps(state, separators=(',', ':')))
            source = SOURCE.read_text().replace('. /lib/functions/gpon-cal.sh', ':').replace('. /lib/functions/onu-identity.sh', ':')
            source = source.replace('/etc/config/gpon', str(root/'gpon'))
            (root/'init').write_text(source)
            harness = r'''
. "$1/init"
HG1_RUNTIME="$1/runtime"
HG1_REBOOT="$1/pending"
HG1_CONFIG_HASH="$1/hash"
LASER_PARAM_DIR="$1/params"
config_load() { :; }
config_get() { export "$1=$HG1_TEST_ENABLED"; }
log() { :; }
hg1_stage_identity() { touch "$HG1_TEST_ROOT/unexpected-stage"; return 1; }
hg1_start_optics
'''
            result = subprocess.run(['/bin/sh', '-c', harness, 'test', str(root)],
                env=dict(os.environ, HG1_TEST_ENABLED=enabled, HG1_TEST_ROOT=str(root)), capture_output=True)
            return {'rc': result.returncode, 'command': (root/'params/hg1_optics').read_text(),
                'pending': (root/'pending').read_text() if (root/'pending').exists() else None,
                'staged': (root/'unexpected-stage').exists()}

    def test_disabling_a_running_optic_requests_stop(self):
        result = self.run_reload(enabled='0')
        self.assertEqual(result['rc'], 0)
        self.assertEqual(result['command'], 'stop\n')
        self.assertFalse(result['staged'])

    def test_unchanged_reload_never_replays_initialization(self):
        self.assertEqual(self.run_reload(), {'rc': 0, 'command': 'untouched', 'pending': None, 'staged': False})

    def test_changed_identity_marks_a_reboot_without_live_replacement(self):
        result = self.run_reload(changed=True)
        self.assertEqual(result['rc'], 0)
        self.assertEqual(result['pending'], 'identity-change\n')
        self.assertEqual(result['command'], 'untouched')
        self.assertFalse(result['staged'])

    def test_older_driver_requires_reboot_after_stop(self):
        result = self.run_reload(running=0)
        self.assertEqual(result['pending'], 'optical-restart\n')
        self.assertEqual(result['command'], 'untouched')
        self.assertFalse(result['staged'])

    def test_clean_stop_can_stage_a_new_optical_start(self):
        result = self.run_reload(running=0, restart_allowed=1)
        self.assertTrue(result['staged'])
        self.assertIsNone(result['pending'])
        self.assertEqual(result['command'], 'untouched')

    def test_optical_fault_stays_latched(self):
        result = self.run_reload(running=0, restart_allowed=0, error=-5)
        self.assertEqual(result['pending'], 'optical-restart\n')
        self.assertEqual(result['command'], 'untouched')
        self.assertFalse(result['staged'])

    def test_invalid_enable_setting_cannot_touch_the_optic(self):
        result = self.run_reload(enabled='invalid')
        self.assertNotEqual(result['rc'], 0)
        self.assertEqual(result['command'], 'untouched')
        self.assertFalse(result['staged'])


if __name__ == '__main__':
    unittest.main()
