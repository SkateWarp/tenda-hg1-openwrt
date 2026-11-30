#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
import copy
import json
from pathlib import Path
import unittest

from join_ale_service import assess


MODULE = Path(__file__).resolve().parents[1]
FIXTURE = MODULE / 'reports/ale-service-join/synthetic-services.json'
SAMPLE = ('stable=1 valid=1 source=0 command=0 mode=0 input_port=2 input_len=1041 '
          'result_port=2 result_len=1041 input_pon_index=5 result_port_mask=192 '
          'result_reason=0 result_l34_translation=0')


class SampleWindow(unittest.TestCase):
    def setUp(self):
        self.before = json.loads(FIXTURE.read_text())
        self.after = copy.deepcopy(self.before)

    def reject(self, sample=SAMPLE):
        with self.assertRaises(ValueError):
            assess(self.before, sample, self.after, 2)

    def test_confirmed_candidate_only(self):
        result = assess(self.before, SAMPLE, self.after, 2)
        self.assertEqual((result['result'], result['input_index'], result['gem'], result['ctp']),
                         ('configured-downstream-candidate', 5, 500, 1))

    def test_reassigned_even_when_returned(self):
        self.after['downstream_cam']['epoch'] = '0000000000000005'
        self.reject()

    def test_inconsistent_same_epoch_table(self):
        self.after['downstream_cam']['bindings'].append(dict(flow=8, gem=810))
        self.reject()

    def test_counter_reset(self):
        for field in ('cam', 'policy'):
            with self.subTest(field=field):
                self.after = copy.deepcopy(self.before)
                if field == 'cam':
                    self.after['downstream_cam']['epoch'] = '0000000000000001'
                else:
                    self.after['policy_generation'] = '0000000000000001'
                self.reject()

    def test_policy_republish_same_shape(self):
        self.after['policy_generation'] = '000000000000000c'
        self.reject()

    def test_module_restarted_same_counters(self):
        self.after['driver_instance'] = '00000000abcdabcd'
        self.reject()

    def test_missing_or_ambiguous_map(self):
        for replacement in ([], [dict(flow=5, gem=500)] * 2,
                            [dict(flow=5, gem=500), dict(flow=7, gem=500)]):
            self.after['downstream_cam']['bindings'] = replacement
            self.reject()

    def test_missing_or_disagreeing_policy(self):
        original = self.before['routes'][0]
        for replacements in ([], [original, original], [dict(original, gem=501)],
                             [dict(original, installed=1)], [dict(original, blocked=1)],
                             [dict(original, direction=1)], [dict(original, installed_flow=7)]):
            self.after['routes'] = replacements
            self.reject()

    def test_second_policy_claims_the_same_slot_for_another_gem(self):
        self.after['routes'].append(dict(self.after['routes'][0], gem=501))
        self.reject()

    def test_saturated_zero_or_closed(self):
        for field, value in [('policy_generation', 'ffffffffffffffff'),
                             ('driver_instance', '0000000000000000'),
                             ('packet_engine_active', False), ('error', True)]:
            self.after = dict(self.before, **{field: value})
            self.reject()
        self.after = copy.deepcopy(self.before)
        self.after['downstream_cam']['ready'] = False
        self.reject()

    def test_unavailable_on_unextended_firmware(self):
        del self.after['downstream_cam']
        self.reject()

    def test_source_and_parser_guards(self):
        for old, new in [('stable=1', 'stable=0'), ('valid=1', 'valid=0'),
                         ('source=0', 'source=1'), ('command=0', 'command=1'),
                         ('mode=0', 'mode=1'), ('input_port=2', 'input_port=0'),
                         ('result_port=2', 'result_port=1'), ('input_pon_index=5', 'input_pon_index=128')]:
            self.reject(SAMPLE.replace(old, new))
        self.reject(SAMPLE + ' input_pon_index=7')


if __name__ == '__main__':
    unittest.main()
