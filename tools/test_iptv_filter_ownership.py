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
    "-j qdisc show"*) echo '[{"kind":"clsact","handle":"ffff:","parent":"ffff:fff1"}]' ;;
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
