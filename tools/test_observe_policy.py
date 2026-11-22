"""Run the workstation observer's on-device service filter with the OpenWrt interpreter."""
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest

import observe_fibre as obs


def policy(rows):
    return dict(schema=1, available=True, compiled=True, error=0,
                packet_engine_active=any(row['installed'] for row in rows), routes=rows,
                graph=dict(routes=len(rows), interworking_points=3, unresolved=2,
                           unsupported=0, conflicts=1,
                           locked=sum(bool(row['flags'] & 8) for row in rows)))


def row(direction, installed, *, flags=0, blocked=0):
    return dict(direction=direction, installed=installed, flags=flags, blocked=blocked,
                gem=3649, ctp=3325, alloc=1553, private_value='PRIVATE-TEXT')


class PolicySummary(unittest.TestCase):
    def test_absent_and_unavailable_are_distinct_from_zero_routes(self):
        self.assertEqual(obs.service_policy_summary({}), {'status': 'unknown'})
        self.assertEqual(obs.service_policy_summary({'policy_available': 0})['status'],
                         'model_unavailable')
        compiled = {'policy_available': 1, 'policy_compiled': 1, 'policy_error': 0}
        self.assertEqual(obs.service_policy_summary(compiled)['status'], 'unknown')
        self.assertEqual(obs.service_policy_summary(dict(compiled, routes=0))['status'], 'empty')
        unresolved = dict(compiled, routes=0, graph_unresolved=2)
        self.assertEqual(obs.service_policy_summary(unresolved)['status'], 'no_resolved_routes')
        self.assertEqual(obs.service_policy_summary(dict(compiled, routes=2, installed_routes=0))['status'],
                         'no_installed_directions')
        self.assertEqual(obs.service_policy_summary(dict(compiled, routes=2, installed_routes=1))['status'],
                         'installed_directions_present')
        compiled.update(policy_compiled=0, policy_error=-28)
        self.assertEqual(obs.service_policy_summary(compiled)['status'], 'compilation_failed')


class OnDeviceFilter(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.ucode = os.environ.get('UCODE') or shutil.which('ucode')
        if not cls.ucode:
            raise unittest.SkipTest('Set UCODE to the OpenWrt host interpreter to run the on-device cases')

    def reduced(self, source):
        with tempfile.TemporaryDirectory() as tmp:
            p = Path(tmp) / 'service policy'
            p.write_text(json.dumps(source) if isinstance(source, dict) else source)
            program = obs.POLICY_UC.replace("'/proc/gpon_services'",json.dumps(str(p)))
            cmd = shlex.quote(self.ucode) + ' -e ' + shlex.quote(program)
            result = subprocess.run(['/bin/sh', '-c', cmd], capture_output=True, text=True, check=True)
            self.assertFalse(result.stderr)
        values = {}
        for line in result.stdout.splitlines():
            key, value = line.split()
            self.assertIn(key, obs.POLICY_METRICS)
            self.assertNotIn(key, values)
            values[key] = int(value)
        for token in ('PRIVATE-TEXT','3649','3325','1553'):
            self.assertNotIn(token, result.stdout)
        return values

    def test_direction_masks_and_restrictions(self):
        p = policy([row(1, 1), row(3, 2, blocked=2), row(3, 3), row(3, 0, flags=8)])
        self.assertEqual(self.reduced(p), dict(
            policy_available=1, policy_compiled=1, policy_error=0, graph_interworking_points=3,
            graph_unresolved=2, graph_unsupported=0, graph_conflicts=1, graph_locked=1,
            routes=4, installed_routes=3, installed_upstream_only=1, installed_downstream_only=1,
            installed_bidirectional=1, partially_installed_routes=1, treatment_restricted_routes=1))
        self.assertEqual(self.reduced(policy([row(2, 2)]))['partially_installed_routes'], 0)
        self.assertEqual(self.reduced(policy([row(3, 3)]*64))['installed_bidirectional'],64)

    def test_white_space_and_zero_routes(self):
        p = policy([])
        self.assertEqual(self.reduced(json.dumps(p, indent=2))['routes'],0)
        self.assertEqual(self.reduced(p)['installed_routes'],0)

    def test_bad_or_partial_graph_preserves_only_known_header(self):
        for key, value in [('compiled', False), ('error', -28), ('available', False),
                           ('graph', None), ('packet_engine_active',False), ('routes',{'x':1})]:
            with self.subTest(key=key):
                p = policy([row(1, 1)])
                p[key] = value
                self.assertEqual(set(self.reduced(p)), {'policy_available','policy_compiled','policy_error'})
        for route in [row(1, 2), row(2, 4), row(0, 0), row(3, True), row(3, 3, blocked=-1)]:
            self.assertNotIn('routes', self.reduced(policy([route])))
        for key,value in [('routes',2),('locked',2),('unsupported',-1)]:
            p = policy([row(3, 3)])
            p['graph'][key] = value
            self.assertNotIn('routes', self.reduced(p))
        self.assertNotIn('routes',self.reduced(policy([row(3, 3)]*65)))
        p = policy([])
        p['schema'] = 2
        self.assertEqual(self.reduced(p),{})
        for malformed in ['null','[]','{','x'*131074]:
            self.assertEqual(self.reduced(malformed),{})


if __name__ == '__main__':
    unittest.main()
