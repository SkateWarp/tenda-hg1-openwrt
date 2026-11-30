"""Exercise IPTV classifier ownership using target tc JSON and the shipped ucode helper."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


UCODE = os.environ.get('HG1_TEST_UCODE') or shutil.which('ucode')
HELPER = Path(__file__).resolve().parents[1] / 'packages/tenda-hg1-gateway-services/files/hg1-iptv-filters.uc'


def rule(pref, kind, action, **options):
    return {
        'protocol': 'ip' if kind == 'flower' else 'all', 'pref': pref, 'kind': kind, 'chain': 0,
        'options': dict(handle=1, skip_hw=True, not_in_hw=True, actions=[dict(action, order=1)], **options),
    }


@unittest.skipUnless(UCODE, 'Set HG1_TEST_UCODE to the OpenWrt host ucode interpreter')
class FilterOwnership(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.receipt = self.root / 'receipt'
        self.calls = self.root / 'tc.log'
        self.device = self.root / 'sys/gpon0.70'
        self.device.mkdir(parents=True)
        (self.device / 'ifindex').write_text('7\n')
        self.helper = self.root / 'helper.uc'
        self.helper.write_text(HELPER.read_text().replace('/var/run/hg1-iptv-filter', str(self.receipt))
                               .replace('/sys/class/net/', str(self.device.parent) + '/'))
        tc = self.root / 'tc'
        tc.write_text('''#!/bin/sh
echo "$*" >> tc.log
case "$*" in
    "-j qdisc show"*) if [ -f shared ]; then cat shared; exit; fi; echo '[{"kind":"clsact","handle":"ffff:","parent":"ffff:fff1"}]' ;;
    "-j filter show"*) if [ -f "$5-$6.json" ]; then cat "$5-$6.json"; else cat "$6.json"; fi ;;
    "filter add dev "*" ingress"*) [ ! -f fail-ingress ] ;;
esac
''')
        tc.chmod(0o700)
        self.drop = rule(26101, 'matchall', dict(kind='gact', control_action={'type': 'drop'},
                         prob={'random_type': 'none', 'control_action': {'type': 'pass'}, 'val': 0}))
        self.redirect = rule(26100, 'flower', dict(kind='mirred', mirred_action='redirect', direction='ingress',
                             to_dev='br-hg1-iptv', control_action={'type': 'stolen'}),
                             keys={'eth_type': 'ipv4', 'dst_ip': '224.0.0.0/4'})
        self.tables()

    def tables(self, ingress=(), egress=()):
        for hook, rows in (('ingress', ingress), ('egress', egress)):
            (self.root / (hook + '.json')).write_text(json.dumps(rows))

    def invoke(self, *args):
        self.calls.write_text('')
        return subprocess.run([UCODE, self.helper, *args], cwd=self.root, capture_output=True, text=True,
                              env=dict(os.environ, PATH=str(self.root) + ':' + os.environ['PATH']))

    def writes(self):
        return [line for line in self.calls.read_text().splitlines() if not line.startswith('-j ')]

    def test_repeat_recognizes_only_the_exact_legacy_rules_with_a_receipt(self):
        self.tables([self.drop, self.redirect], [self.drop])
        self.assertNotEqual(self.invoke('apply', 'gpon0.70').returncode, 0)
        self.assertEqual(self.writes(), [])
        self.assertFalse(self.receipt.exists())
        self.receipt.write_text('gpon0.70 7\n')
        self.assertEqual(self.invoke('apply', 'gpon0.70').returncode, 0)
        self.assertEqual(self.writes(), [])
        self.redirect['options']['keys']['dst_ip'] = '225.0.0.0/8'
        self.tables([self.drop, self.redirect], [self.drop])
        self.assertNotEqual(self.invoke('apply', 'gpon0.70').returncode, 0)
        self.assertEqual(self.writes(), [])

    def test_split_vlan_guards_match_only_their_claimed_protocol_and_cookie(self):
        for role, pref, proto, cookie in [
            ('membership', 26098, 'udp', '4950545604'),
            ('data-control', 26099, '0x02', '4950545605'),
        ]:
            with self.subTest(role=role):
                receipt = self.root / ('receipt-' + role)
                keys = dict(eth_type='ipv4', ip_proto=proto)
                if role == 'membership':
                    keys['dst_ip'] = '224.0.0.0/4'
                drop = rule(pref, 'flower', dict(kind='gact', cookie=cookie,
                            control_action={'type': 'drop'}), keys=keys)
                receipt.write_text('gpon0.70 7 v2\n')
                self.tables([drop], [])
                self.assertEqual(self.invoke(role, 'apply', 'gpon0.70').returncode, 0)
                self.assertEqual(self.writes(), [])
                drop['options']['keys']['ip_proto'] = 'tcp'
                self.tables([drop], [])
                self.assertNotEqual(self.invoke(role, 'apply', 'gpon0.70').returncode, 0)
                self.assertEqual(self.invoke(role, 'remove').returncode, 0)
                self.assertEqual(self.writes(), [])
                self.assertFalse(receipt.exists())

    def test_detached_redirect_only_rebinds_the_recorded_v2_action(self):
        control = self.device.parent / 'br-hg1-iptv'
        (control / 'bridge').mkdir(parents=True)
        (control / 'ifindex').write_text('18\n')
        (control / 'bridge/stp_state').write_text('0\n')
        action = self.redirect['options']['actions'][0]
        action.update(to_dev='*', cookie='4950545603', bind=1)
        self.drop['options']['actions'][0]['cookie'] = '4950545602'
        egress = json.loads(json.dumps(self.drop))
        egress['options']['actions'][0]['cookie'] = '4950545601'
        self.tables([self.drop, self.redirect], [egress])
        for record in [None, 'gpon0.70 7\n', 'gpon0.70 8 v2\n']:
            if record:
                self.receipt.write_text(record)
            self.assertNotEqual(self.invoke('apply', 'gpon0.70').returncode, 0)
            self.assertEqual(self.writes(), [])
        self.receipt.write_text('gpon0.70 7 v2\n')
        for attr, value in [('cookie', '123456'), ('to_dev', 'other'), ('bind', 2)]:
            original = action[attr]
            action[attr] = value
            self.tables([self.drop, self.redirect], [egress])
            self.assertNotEqual(self.invoke('apply', 'gpon0.70').returncode, 0)
            self.assertEqual(self.writes(), [])
            action[attr] = original
        action['to_blockid'] = 93
        self.tables([self.drop, self.redirect], [egress])
        self.assertNotEqual(self.invoke('apply', 'gpon0.70').returncode, 0)
        self.assertEqual(self.writes(), [])
        del action['to_blockid']
        self.tables([self.drop, self.redirect, self.redirect], [egress])
        self.assertNotEqual(self.invoke('apply', 'gpon0.70').returncode, 0)
        self.assertEqual(self.writes(), [])
        self.tables([self.drop, self.redirect], [egress])
        shared = self.root / 'shared'
        shared.write_text(json.dumps([{'kind': 'clsact', 'handle': 'ffff:', 'parent': 'ffff:fff1',
                                       'ingress_block': 93}]))
        self.assertNotEqual(self.invoke('apply', 'gpon0.70').returncode, 0)
        self.assertEqual(self.writes(), [])
        shared.unlink()
        (control / 'bridge/stp_state').unlink()
        self.assertNotEqual(self.invoke('apply', 'gpon0.70').returncode, 0)
        self.assertEqual(self.writes(), [])
        (control / 'bridge/stp_state').write_text('0\n')
        result = self.invoke('apply', 'gpon0.70')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(len(self.writes()), 2)
        self.assertTrue(self.writes()[0].startswith('filter del dev gpon0.70 ingress pref 26100 '))
        self.assertIn('action mirred ingress redirect dev br-hg1-iptv cookie 4950545603', self.writes()[1])
        self.assertEqual(self.invoke('remove').returncode, 0)
        self.assertEqual(len(self.writes()), 3)
        self.assertIn('ingress pref 26100', self.writes()[0])

    def test_bridge_incarnation_changes_while_adding_redirect(self):
        bridge = self.device.parent / 'br-hg1-iptv'
        (bridge / 'bridge').mkdir(parents=True)
        (bridge / 'bridge/stp_state').write_text('0\n')
        self.receipt.write_text('gpon0.70 7 v2\n')
        ingress_drop = self.drop
        ingress_drop['options']['actions'][0]['cookie'] = '4950545602'
        egress_drop = json.loads(json.dumps(ingress_drop))
        egress_drop['options']['actions'][0]['cookie'] = '4950545601'
        self.redirect['options']['actions'][0].update(to_dev='*', cookie='4950545603', bind=1)
        # The tc stub changes the bridge identity within the exclusive add. Mutate
        # the apparent live filter as well, so a nonzero exit cannot masquerade as cleanup.
        tc = self.root / 'tc'
        original = tc.read_text()
        tc.write_text(original.replace('case "$*" in', '''case "$*" in
    "filter del dev gpon0.70 ingress pref 26100 "*) cp guards.json ingress.json; exit $? ;;
    "filter add dev gpon0.70 ingress pref 26100 "*)
        cp raced.json ingress.json || exit 1
        echo 19 > sys/br-hg1-iptv/ifindex
        if [ -e source-replaced ]; then echo 8 > sys/gpon0.70/ifindex; fi
        if [ -e share-after ]; then cp share-after shared; fi
        exit 0 ;;
'''))
        (self.root / 'guards.json').write_text(json.dumps([ingress_drop]))
        for case in ('owned', 'detached', 'foreign', 'source-replaced', 'shared-block', 'multi-bind'):
            with self.subTest(case=case):
                for name in ('source-replaced', 'share-after', 'shared'):
                    path = self.root / name
                    if path.exists():
                        path.unlink()
                (bridge / 'ifindex').write_text('18\n')
                (self.device / 'ifindex').write_text('7\n')
                self.tables([ingress_drop, self.redirect], [egress_drop])
                live = json.loads(json.dumps(self.redirect))
                action = live['options']['actions'][0]
                action['to_dev'] = '*' if case == 'detached' else 'br-hg1-iptv'
                if case == 'foreign':
                    action['cookie'] = '112233'
                if case == 'multi-bind':
                    action['bind'] = 2
                if case == 'source-replaced':
                    (self.root / 'source-replaced').touch()
                if case == 'shared-block':
                    (self.root / 'share-after').write_text(json.dumps([
                        dict(kind='clsact', handle='ffff:', parent='ffff:fff1', ingress_block=93)]))
                (self.root / 'raced.json').write_text(json.dumps([ingress_drop, live]))
                result = self.invoke('apply', 'gpon0.70')
                self.assertNotEqual(result.returncode, 0)
                should_remove = case in ('owned', 'detached')
                remaining = json.loads((self.root / 'ingress.json').read_text())
                self.assertEqual(remaining, [ingress_drop] if should_remove else [ingress_drop, live])
                self.assertEqual(json.loads((self.root / 'egress.json').read_text()), [egress_drop])
                self.assertEqual(len(self.writes()), 3 if should_remove else 2)
                self.assertTrue(self.receipt.is_file())

    def test_new_receipt_does_not_claim_an_untagged_filter_and_stop_leaves_it_intact(self):
        self.tables([self.drop], [self.drop])
        self.receipt.write_text('gpon0.70 7 v2\n')
        self.assertNotEqual(self.invoke('apply', 'gpon0.70').returncode, 0)
        self.assertEqual(self.writes(), [])
        self.assertEqual(self.invoke('remove').returncode, 0)
        self.assertEqual(self.writes(), [])
        self.assertFalse(self.receipt.exists())

    def test_ifindex_change_prevents_teardown_of_a_reused_interface_name(self):
        self.tables([self.redirect, self.drop], [self.drop])
        self.receipt.write_text('gpon0.70 6\n')
        self.assertEqual(self.invoke('remove').returncode, 0)
        self.assertEqual(self.calls.read_text(), '')
        self.assertFalse(self.receipt.exists())

    def test_switching_vlan_preserves_old_guards_on_conflict_and_partial_failure(self):
        target = self.device.parent / 'gpon0.71'
        target.mkdir()
        (target / 'ifindex').write_text('8\n')
        target_ingress = self.root / 'gpon0.71-ingress.json'
        target_ingress.write_text(json.dumps([self.drop]))
        (self.root / 'gpon0.71-egress.json').write_text('[]')
        self.tables([self.redirect, self.drop], [self.drop])
        self.receipt.write_text('gpon0.70 7\n')
        self.assertNotEqual(self.invoke('apply', 'gpon0.71').returncode, 0)
        self.assertEqual(self.writes(), [])
        self.assertEqual(self.receipt.read_text(), 'gpon0.70 7\n')
        target_ingress.write_text('[]')
        (self.root / 'fail-ingress').touch()
        self.assertNotEqual(self.invoke('apply', 'gpon0.71').returncode, 0)
        self.assertEqual(self.receipt.read_text(), 'gpon0.70 7\n')
        self.assertTrue(all(line.startswith('filter add dev gpon0.71') for line in self.writes()))
        self.assertEqual((self.root / 'receipt.pending').read_text(), 'gpon0.71 8 v2\n')
        (self.root / 'fail-ingress').unlink()
        self.assertEqual(self.invoke('apply', 'gpon0.71').returncode, 0)
        writes = self.writes()
        self.assertEqual(len(writes), 6)
        self.assertTrue(all(line.startswith('filter add dev gpon0.71') for line in writes[:3]))
        self.assertTrue(all(line.startswith('filter del dev gpon0.70') for line in writes[3:]))
        self.assertEqual(self.receipt.read_text(), 'gpon0.71 8 v2\n')
        self.assertFalse((self.root / 'receipt.pending').exists())

    def test_setup_leaves_installed_guards_in_place_after_a_failure(self):
        (self.root / 'fail-ingress').touch()
        self.assertNotEqual(self.invoke('apply', 'gpon0.70').returncode, 0)
        writes = self.writes()
        self.assertEqual(len(writes), 2)
        self.assertIn('egress', writes[0])
        self.assertIn('ingress', writes[1])
        self.assertTrue(all(line.startswith('filter add ') and 'action drop' in line for line in writes))
        self.assertEqual(self.receipt.read_text(), 'gpon0.70 7 v2\n')


if __name__ == '__main__':
    unittest.main()
