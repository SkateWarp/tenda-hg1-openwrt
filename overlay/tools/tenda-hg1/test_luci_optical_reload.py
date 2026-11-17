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
    def fingerprint(self, text, failed=False, command='hg1_config_fingerprint'):
        source = SOURCE.read_text()
        first = source.index('hg1_config_fingerprint() {')
        helper = source[first:source.index('\nhg1_recovery_supported()', first)]
        script = 'uci() { [ "$UCI_FAILED" = 0 ] || return 1; printf "%s" "$UCI_TEXT"; };\n' + helper + '\n' + command + '\n'
        return subprocess.run(['/bin/sh','-c',script], capture_output=True, text=True,
            env=dict(os.environ, UCI_TEXT=text, UCI_FAILED='1' if failed else '0'))

    def test_policy_changes_preserve_the_staged_identity_fingerprint(self):
        base = "gpon.optical=optical\ngpon.optical.enabled='1'\ngpon.optical.recovery='automatic'\ngpon.identity.sn='TEST01234567'"
        a = self.fingerprint(base)
        b = self.fingerprint(base.replace("'automatic'", "'manual'"))
        c = self.fingerprint(base.replace('TEST01234567', 'TEST89ABCDEF'))
        self.assertEqual(a.returncode, 0)
        self.assertEqual(a.stdout, b.stdout)
        self.assertNotEqual(a.stdout, c.stdout)
        kept = '\n'.join(line for line in base.splitlines() if not line.startswith('gpon.optical.recovery='))+'\n'
        self.assertEqual(a.stdout.strip(), hashlib.sha256(kept.encode()).hexdigest())

    def test_failed_or_empty_uci_cannot_become_a_valid_fingerprint(self):
        for result in (self.fingerprint('', False), self.fingerprint('gpon.optical=optical', True)):
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(result.stdout, '')

    def test_fingerprint_excludes_only_the_live_options(self):
        a = self.fingerprint("gpon.identity.recovery='one'")
        b = self.fingerprint("gpon.identity.recovery='two'")
        self.assertNotEqual(a.stdout, b.stdout)
        base = "gpon.identity=gpon\ngpon.identity.service_vlan='100'\ngpon.identity.service_vlan_other='a'"
        self.assertEqual(self.fingerprint(base).stdout, self.fingerprint(base.replace('100', '200')).stdout)
        self.assertNotEqual(self.fingerprint(base).stdout, self.fingerprint(base.replace("'a'", "'b'")).stdout)

    def test_previous_fingerprint_is_accepted_against_the_same_saved_configuration(self):
        text = "gpon.identity=gpon\ngpon.identity.service_vlan='100'\ngpon.optical.recovery='automatic'"
        result = self.fingerprint(text, command='''
previous=$(hg1_config_fingerprint legacy) || exit 1
current=$(hg1_config_fingerprint) || exit 1
[ "$current" != "$previous" ] && hg1_config_matches "$current" "$previous"
''')
        self.assertEqual(result.returncode, 0, result.stderr)

    def run_reload(self, enabled='1', running=1, attempted=1, changed=False,
                   restart_allowed=None, error=0, supported=False, policy='automatic',
                   action='hg1_start_optics', export_rc=0, command_rc=0, fingerprint=None,
                   allowed=1, inspect_status=False, delivery='attempted', vlan_rc=0, inspect_vlan=False):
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
            if supported:
                state['recovery'] = {'allowed': allowed, 'pending': 0}
            (root/'runtime').write_text(json.dumps(state, separators=(',', ':')))
            source = SOURCE.read_text().replace('. /lib/functions/gpon-cal.sh', ':').replace('. /lib/functions/onu-identity.sh', ':')
            source = source.replace('. /lib/functions/onu-software-version.sh', ':')
            source = source.replace('/etc/config/gpon', str(root/'gpon'))
            source = source.replace('/usr/sbin/hg1-network sync-service-vlan', 'sync_service_vlan')
            (root/'init').write_text(source)
            (root/'rtk').write_text('''#!/bin/sh
[ "$1" = -p ] && [ "$2" = config ] && [ "$3" = hg1_optics_export ] || exit 99
touch "$HG1_TEST_ROOT/exported"
exit "$HG1_TEST_EXPORT_RC"
''')
            (root/'rtk').chmod(0o755)
            harness = r'''
. "$1/init"
HG1_RUNTIME="$1/runtime"
HG1_STATUS="$1/status"
HG1_REBOOT="$1/pending"
HG1_CONFIG_HASH="$1/hash"
LASER_PARAM_DIR="$1/params"
config_load() { :; }
config_get() {
    case "$3" in enabled) export "$1=$HG1_TEST_ENABLED" ;; recovery) export "$1=$HG1_TEST_POLICY" ;; *) return 1 ;; esac
}
log() { :; }
start() { printf 'retry-service\n' > "$LASER_PARAM_DIR/hg1_optics"; }
restart() { printf 'unexpected-restart\n' > "$LASER_PARAM_DIR/hg1_optics"; }
sync_service_vlan() {
    if grep -q '"running":1' "$HG1_RUNTIME"; then
        printf 'running\n' > "$HG1_TEST_ROOT/service-vlan"
    else
        printf 'stopped\n' > "$HG1_TEST_ROOT/service-vlan"
    fi
    return "$HG1_TEST_VLAN_RC"
}
hg1_stage_identity() { touch "$HG1_TEST_ROOT/unexpected-stage"; return 1; }
hg1_config_fingerprint() {
    if [ -n "$HG1_TEST_FINGERPRINT" ]; then printf '%s\n' "$HG1_TEST_FINGERPRINT";
    else sha256sum "$HG1_TEST_ROOT/gpon" | cut -d ' ' -f1; fi
}
hg1_optics_blocked() { return 0; }
RTK="$HG1_TEST_ROOT/rtk"
HG1_CAL="$HG1_TEST_ROOT/calibration"
if [ "$HG1_TEST_ACTION" = recover ]; then
    hg1_optical_command() {
        printf '%s\n' "$1" > "$LASER_PARAM_DIR/hg1_optics"
        [ "$HG1_TEST_COMMAND_RC" = 0 ] || return "$HG1_TEST_COMMAND_RC"
        printf '{"running":1,"recovery":{"allowed":0,"pending":0}}' > "$HG1_RUNTIME"
    }
fi
test_first_start_failure() {
    rm -f "$HG1_CONFIG_HASH"
    hg1_stage_identity() { printf 'stage\n' >> "$HG1_TEST_ROOT/unexpected-stage"; }
    hg1_optical_command() {
        printf '%s\n' "$1" > "$LASER_PARAM_DIR/hg1_optics"
        if [ "$1" = start ]; then
            printf '{"attempted":1,"running":0,"error":-5,"recovery":{"allowed":1,"pending":0}}' > "$HG1_RUNTIME"
            return 1
        fi
        if [ "$1" = recover ]; then
            printf '{"attempted":1,"running":1,"error":0,"recovery":{"allowed":0,"pending":0}}' > "$HG1_RUNTIME"
        fi
    }
    # The initial analog fault must stop the preflight retry worker.
    try_identity || return 90
    grep -q '"error":-5' "$HG1_RUNTIME" || return 91
    [ -s "$HG1_CONFIG_HASH" ] || return 92
    recover || return 93
    [ "$(wc -l < "$HG1_TEST_ROOT/unexpected-stage")" = 1 ]
}
test_command_delivery() {
    rm -f "$HG1_CONFIG_HASH"
    hg1_stage_identity() { touch "$HG1_TEST_ROOT/unexpected-stage"; }
    hg1_optical_command() {
        printf '%s\n' "$1" > "$LASER_PARAM_DIR/hg1_optics"
        [ "$1" = start ] || return 0
        case "$HG1_TEST_DELIVERY" in
            none) printf '{"attempted":0,"running":0}' > "$HG1_RUNTIME" ;;
            unknown) rm -f "$HG1_RUNTIME" ;;
            attempted) printf '{"attempted":1,"running":0,"error":-5}' > "$HG1_RUNTIME" ;;
            *) return 98 ;;
        esac
        return 1
    }
    try_identity
}
"$HG1_TEST_ACTION"
'''
            result = subprocess.run(['/bin/sh', '-c', harness, 'test', str(root)],
                env=dict(os.environ, HG1_TEST_ENABLED=enabled, HG1_TEST_ROOT=str(root),
                         HG1_TEST_POLICY=policy, HG1_TEST_ACTION=action,
                         HG1_TEST_FINGERPRINT=fingerprint or '',
                         HG1_TEST_DELIVERY=delivery,
                         HG1_TEST_VLAN_RC=str(vlan_rc),
                         HG1_TEST_EXPORT_RC=str(export_rc), HG1_TEST_COMMAND_RC=str(command_rc)), capture_output=True)
            answer = {'rc': result.returncode, 'command': (root/'params/hg1_optics').read_text(),
                'pending': (root/'pending').read_text() if (root/'pending').exists() else None,
                'staged': (root/'unexpected-stage').exists(), 'exported': (root/'exported').exists()}
            if fingerprint is not None:
                answer['saved_hash'] = (root/'hash').read_text().strip()
            if inspect_status:
                answer['status'] = json.loads((root/'status').read_text()) if (root/'status').exists() else None
            if inspect_vlan:
                vlan_event = root/'service-vlan'
                answer['service_vlan'] = vlan_event.exists()
                answer['service_vlan_runtime'] = vlan_event.read_text().strip() if vlan_event.exists() else None
            return answer

    def test_disabling_a_running_optic_requests_stop(self):
        result = self.run_reload(enabled='0')
        self.assertEqual(result['rc'], 0)
        self.assertEqual(result['command'], 'stop\n')
        self.assertFalse(result['staged'])

    def test_unchanged_reload_never_replays_initialization(self):
        self.assertEqual(self.run_reload(), {'rc': 0, 'command': 'untouched', 'pending': None, 'staged': False, 'exported': False})

    def test_changed_identity_marks_a_reboot_without_live_replacement(self):
        result = self.run_reload(changed=True, inspect_vlan=True)
        self.assertEqual(result['rc'], 0)
        self.assertEqual(result['pending'], 'identity-change\n')
        self.assertEqual(result['command'], 'untouched')
        self.assertFalse(result['staged'])
        self.assertFalse(result['service_vlan'])

    def test_gpon_reload_dispatches_the_saved_vid_without_replaying_optical_startup(self):
        result = self.run_reload(supported=True, action='reload_service', inspect_vlan=True)
        self.assertEqual(result['rc'], 0)
        self.assertTrue(result['service_vlan'])
        self.assertIsNone(result['pending'])
        self.assertEqual(result['command'], 'automatic\n')
        self.assertFalse(result['staged'] or result['exported'])

    def test_gpon_reload_preserves_optics_and_reports_a_refused_vid(self):
        result = self.run_reload(supported=True, action='reload_service', vlan_rc=1, inspect_vlan=True)
        self.assertEqual(result['rc'], 0)
        self.assertTrue(result['service_vlan'])
        self.assertEqual(result['pending'], 'service-vlan\n')
        self.assertEqual(result['command'], 'automatic\n')
        self.assertFalse(result['staged'] or result['exported'])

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

    def test_new_driver_reload_applies_policy_without_reinitialization(self):
        result = self.run_reload(supported=True)
        self.assertEqual(result['rc'], 0)
        self.assertEqual(result['command'], 'automatic\n')
        self.assertFalse(result['staged'] or result['exported'])

    def test_saved_identity_change_cancels_automatic_recovery(self):
        result = self.run_reload(supported=True, changed=True)
        self.assertEqual(result['pending'], 'identity-change\n')
        self.assertEqual(result['command'], 'manual\n')
        self.assertFalse(result['staged'] or result['exported'])

    def test_recoverable_fault_reload_does_not_request_reboot(self):
        result = self.run_reload(supported=True, running=0, restart_allowed=0, error=-5)
        self.assertEqual(result['rc'], 0)
        self.assertIsNone(result['pending'])
        self.assertEqual(result['command'], 'automatic\n')
        self.assertFalse(result['staged'] or result['exported'])

    def test_a_deferred_vid_keeps_automatic_recovery_available(self):
        result = self.run_reload(supported=True, running=0, restart_allowed=0, error=-5,
                                 vlan_rc=1, inspect_vlan=True)
        self.assertEqual(result['rc'], 0)
        self.assertEqual(result['pending'], 'service-vlan\n')
        self.assertEqual(result['command'], 'automatic\n')
        self.assertEqual(result['service_vlan_runtime'], 'stopped')
        self.assertFalse(result['staged'] or result['exported'])

    def test_unrecoverable_fault_keeps_the_reboot_action_visible(self):
        result = self.run_reload(supported=True, running=0, restart_allowed=0, error=-5, allowed=0)
        self.assertEqual(result['pending'], 'optical-restart\n')
        self.assertEqual(result['command'], 'manual\n')
        self.assertFalse(result['staged'] or result['exported'])

    def test_explicit_recovery_uses_factory_export_without_identity_staging(self):
        result = self.run_reload(supported=True, running=0, action='recover')
        self.assertEqual(result['rc'], 0)
        self.assertEqual(result['command'], 'recover\n')
        self.assertTrue(result['exported'])
        self.assertFalse(result['staged'])

    def test_recovery_refuses_disabled_or_changed_or_older_driver(self):
        for overrides in ({'enabled':'0'}, {'changed':True}, {'supported':False}, {'allowed':0}):
            args = dict(supported=True, running=0, action='recover')
            args.update(overrides)
            result = self.run_reload(**args)
            self.assertNotEqual(result['rc'], 0)
            self.assertEqual(result['command'], 'untouched')
            self.assertFalse(result['exported'] or result['staged'])

    def test_recovery_reconciles_the_vid_only_after_returning_to_running(self):
        for vlan_rc, pending in ((0, None), (1, 'service-vlan\n')):
            with self.subTest(vlan_rc=vlan_rc):
                result = self.run_reload(supported=True, running=0, action='recover',
                                         vlan_rc=vlan_rc, inspect_vlan=True)
                self.assertEqual(result['rc'], 0)
                self.assertEqual(result['command'], 'recover\n')
                self.assertEqual(result['service_vlan_runtime'], 'running')
                self.assertEqual(result['pending'], pending)
                self.assertTrue(result['exported'])
                self.assertFalse(result['staged'])

    def test_recovery_failure_is_not_reported_as_success(self):
        for overrides in ({'export_rc':1}, {'command_rc':1}):
            result = self.run_reload(supported=True, running=0, action='recover', **overrides)
            self.assertNotEqual(result['rc'], 0)
            self.assertTrue(result['exported'])
            self.assertFalse(result['staged'])

    def test_disabling_a_faulted_attempt_still_requests_stop(self):
        result = self.run_reload(enabled='0', running=0, attempted=1, supported=True)
        self.assertEqual(result['rc'], 0)
        self.assertEqual(result['command'], 'stop\n')

    def test_failed_first_start_can_recover_without_reboot_or_identity_restage(self):
        result = self.run_reload(supported=True, running=0, attempted=0,
                                 restart_allowed=0, action='test_first_start_failure')
        self.assertEqual(result['rc'], 0)
        self.assertEqual(result['command'], 'recover\n')
        self.assertTrue(result['staged'] and result['exported'])

    def test_preflight_failure_requests_a_retry_without_an_analog_command(self):
        result = self.run_reload(supported=True, running=0, attempted=0,
                                 restart_allowed=0, action='try_identity')
        self.assertNotEqual(result['rc'], 0)
        self.assertEqual(result['command'], 'untouched')
        self.assertTrue(result['staged'])

    def test_calibration_export_failure_clears_the_validated_status(self):
        result = self.run_reload(supported=True, running=0, action='recover', export_rc=1, inspect_status=True)
        self.assertNotEqual(result['rc'], 0)
        self.assertEqual(result['status']['reason'], 'export-failed')
        self.assertFalse(result['status']['plan_valid'])
        self.assertTrue(result['status']['digital_profile_staged'])
        self.assertEqual(result['command'], 'untouched')

    def test_stop_service_requests_shutdown_even_when_faulted(self):
        result = self.run_reload(supported=True, running=0, action='stop_service')
        self.assertEqual(result['rc'], 0)
        self.assertEqual(result['command'], 'stop\n')
        self.assertFalse(result['staged'] or result['exported'])

    def test_reload_service_preserves_a_healthy_optical_session(self):
        result = self.run_reload(supported=True, action='reload_service')
        self.assertEqual(result['rc'], 0)
        self.assertEqual(result['command'], 'automatic\n')
        self.assertFalse(result['staged'] or result['exported'])

    def test_reload_service_retries_a_pre_analog_refusal(self):
        result = self.run_reload(supported=True, running=0, attempted=0, action='reload_service')
        self.assertEqual(result['rc'], 0)
        self.assertEqual(result['command'], 'retry-service\n')
        self.assertTrue(result['staged'])

    def test_command_replay_requires_proof_that_no_analog_attempt_began(self):
        for delivery, retry in (('none', True), ('unknown', False), ('attempted', False)):
            result = self.run_reload(supported=True, running=0, attempted=0,
                                     action='test_command_delivery', delivery=delivery)
            self.assertEqual(result['rc'] != 0, retry, delivery)
            self.assertEqual(result['command'], 'start\n')
            self.assertTrue(result['staged'] and result['exported'])

    def test_same_boot_package_upgrade_migrates_the_legacy_hash(self):
        result = self.run_reload(fingerprint='f'*64)
        self.assertEqual(result['rc'], 0)
        self.assertIsNone(result['pending'])
        self.assertEqual(result['saved_hash'], 'f'*64)
        self.assertEqual(result['command'], 'untouched')
        self.assertFalse(result['staged'])


if __name__ == '__main__':
    unittest.main()
