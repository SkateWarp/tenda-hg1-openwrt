#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
import unittest
from dataclasses import replace
from unittest.mock import Mock

from qualify_switch_ale import OWNED, UNMATCHED, RegisterModel, Settings, Unqualified, qualify


class SwitchAleTest(unittest.TestCase):
    def setUp(self):
        self.reg = RegisterModel()
        self.original_words = self.reg.save_input()

    def rejected(self, reason):
        with self.assertRaisesRegex((Unqualified, OSError), reason):
            qualify(self.reg)
        self.assertEqual(self.reg.settings, Settings())
        self.assertFalse(self.reg.valid)
        self.assertFalse(self.reg.result_valid)
        self.assertEqual(self.reg.save_input(), self.original_words)

    def after_submit(self, inject):
        submit = self.reg.submit
        def wrapped():
            old = self.reg.output
            accepted = submit()
            if self.reg.requests == 3:  # sibling B, immediately after routed A
                inject(old)
            return accepted
        self.reg.submit = wrapped

    def test_switch_owned_sibling_owned_same_headers_and_restore(self):
        rows = qualify(self.reg)
        self.assertEqual([r['sid'] for r in rows], [13, 27, 13])
        self.assertEqual([r['translated'] for r in rows], [True, False, True])
        self.assertEqual([r['egress'] for r in rows], ['lan', 'cpu', 'lan'])
        self.assertEqual(self.reg.hits(), (2, 2))  # includes preconditioning trap
        self.assertEqual(self.reg.settings, Settings())
        self.assertFalse(self.reg.valid)
        self.assertFalse(self.reg.result_valid)
        self.assertEqual(self.reg.save_input(), self.original_words)

    def test_owned_index_without_matching_tuple_does_not_translate(self):
        self.reg.configure(Settings('switch-user', 'single', OWNED.sid))
        self.reg.write_input(replace(OWNED, session=1))
        self.reg.submit()
        self.assertEqual(self.reg.output, UNMATCHED)
        self.assertEqual(self.reg.hits(), (1, 0))

    def test_unrestored_synthetic_header_prevents_pass(self):
        self.reg.restore_input = lambda words: None
        with self.assertRaisesRegex(Unqualified, 'restoration failed'):
            qualify(self.reg)
        self.assertEqual(self.reg.settings, Settings())

    def test_stale_hsa_even_with_new_input_and_incremented_counter(self):
        self.after_submit(lambda old: setattr(self.reg, 'output', old))
        self.rejected('output did not change')

    def test_fresh_hsa_for_wrong_sid(self):
        self.after_submit(lambda old: setattr(self.reg, 'input', replace(self.reg.input, sid=13)))
        self.rejected('header mismatch')

    def test_fresh_hsa_for_wrong_session(self):
        self.after_submit(lambda old: setattr(self.reg, 'input', replace(self.reg.input, session=1)))
        self.rejected('header mismatch')

    def test_l34_only_descriptor_rejected_before_staging(self):
        self.reg.engine = 'l34'
        self.rejected('requires switch ALE')
        self.assertEqual(self.reg.requests, 0)

    def test_torn_header_never_submitted(self):
        write = self.reg.write_word
        def fail(name, value):
            if self.reg.requests == 2 and name == 'session':
                raise OSError('simulated header write failure')
            return write(name, value)
        self.reg.write_word = fail
        self.rejected('header write failure')
        self.assertEqual(self.reg.requests, 2)

    def test_failed_header_status_cannot_submit_old_words(self):
        # A DAL-like error return is nonzero and truthy in Python.
        self.reg.write_input = lambda header: -5
        self.rejected('header write unacknowledged')
        self.assertEqual(self.reg.requests, 0)

    def test_missing_submit_ack_even_with_credible_hsa(self):
        submit = self.reg.submit
        def ambiguous():
            submit()
            return None
        self.reg.submit = ambiguous
        self.rejected('submission unacknowledged')

    def test_latched_valid_cannot_prove_fresh_result(self):
        self.reg.valid = True
        def disarm():
            if self.reg.disarm.call_count > 1:
                self.reg.valid = False
        self.reg.disarm = Mock(side_effect=disarm)
        self.rejected('did not disarm')
        self.assertEqual(self.reg.requests, 0)

    def test_no_decision_is_inconclusive(self):
        self.after_submit(lambda old: setattr(self.reg, 'valid', False))
        self.rejected('missing fresh')

    def test_old_matching_result_with_fresh_input_but_no_new_hsa(self):
        # Old trapped HSA from the preconditioning sample looks correct for B.
        # Input, entire HSA payload and the two hit counters are credible.
        submit = self.reg.submit
        cached = []
        def replay():
            accepted = submit()
            if self.reg.requests == 1:
                cached.append(self.reg.output)
            elif self.reg.requests == 3:
                self.reg.output = cached[0]
                self.reg.result_valid = False
            return accepted
        self.reg.submit = replay
        self.rejected('missing fresh')

    def test_wrong_negative_reason(self):
        self.after_submit(lambda old: setattr(self.reg, 'output', replace(self.reg.output, reason='no-route')))
        self.rejected('unexpected switch decision')

    def test_sibling_translated(self):
        self.after_submit(lambda old: setattr(self.reg, 'output', replace(old, egress='other')))
        self.rejected('unexpected switch decision')

    def test_unattributed_counter(self):
        self.after_submit(lambda old: setattr(self.reg, 'allowed', self.reg.allowed + 1))
        self.rejected('ambiguous ACL match')

    def test_existing_capture_is_left_alone(self):
        busy = Settings('parser', 'single', 3)
        self.reg.configure(busy)
        with self.assertRaisesRegex(Unqualified, 'resources busy'):
            qualify(self.reg)
        self.assertEqual(self.reg.settings, busy)
        self.assertEqual(self.reg.requests, 0)

    def test_restore_failure_prevents_pass(self):
        configure = self.reg.configure
        self.reg.configure = lambda value: configure(value) if value.guard_sid == 13 else None
        with self.assertRaisesRegex(Unqualified, 'restoration failed'):
            qualify(self.reg)


if __name__ == '__main__':
    unittest.main()
