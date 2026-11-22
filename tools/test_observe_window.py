"""Deterministic timing, attribution and transport-failure cases for the fibre observer."""
import contextlib
from io import StringIO
from types import SimpleNamespace
import unittest
from unittest.mock import MagicMock, patch

import observe_fibre as obs


class Clock:
    def __init__(self):
        self.now = 0

    def monotonic(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds


def health(state=5, data=0, replies=0):
    values = dict(onu_state=state, los=int(state != 5), driver_ready=1, activation_ready=1,
                  init_error=0, nic_reset_pending=0, o5_lost=0, omci_fake_ok_replies=0,
                  event_ring=1, reply_attempts=replies)
    if data is not None:
        values['data_ms'] = data
    return values


class ObservationWindowTests(unittest.TestCase):
    def run_window(self, samples, *, before=0, after=0, hold=4, duration=10, interval=2,
                   first_fibre=False):
        clock = Clock()
        args = SimpleNamespace(hold=hold, duration=duration, interval=interval,
                               first_fibre=first_fibre)
        self.messages = StringIO()
        inventories = iter([before, after])
        frames = iter(samples)
        self.result = {}
        self.sample_start = []
        self.inventory_start = []

        def remote(client, command, timeout=18):
            if command == obs.MIB:
                self.inventory_start.append(clock.now)
                delay = next(inventories)
                if isinstance(delay, Exception):
                    raise delay
                clock.sleep(delay)
                return 0, 'enumeration complete\ninstances 1\nupload_rows_dropped 0\nclass 256 1'
            self.assertEqual(command, obs.SAMPLE)
            self.sample_start.append(clock.now)
            delay, value = next(frames)
            clock.sleep(delay)
            if isinstance(value, Exception):
                raise value
            return 0, '\n'.join(f'{key} {n}' for key, n in value.items())

        with patch.object(obs, 'time', clock), patch.object(obs, 'run', side_effect=remote), \
             patch.object(obs, 'pinned_connection', return_value=contextlib.nullcontext(None)), \
             contextlib.redirect_stdout(self.messages):
            obs.observe(args, self.result)
        return self.result

    def test_first_fibre_arms_at_disconnected_o1_with_confirmed_gates(self):
        baseline = dict(health(1), loss_tx_inhibit=1, loss_gate_fault=0, optical_init_errno=0,
                        hg1_identity_staged=1, dis_journal_idle=1, omci_fake_ok_enabled=0)
        o5 = dict(baseline, onu_state=5, los=0, loss_tx_inhibit=0)
        result = self.run_window([(0, baseline)]+[(0, o5)]*4, first_fibre=True)
        self.assertIn('Observer armed', self.messages.getvalue())
        self.assertTrue(result['first_fibre_readiness']['ready'])
        self.assertTrue(result['final_o5_sustained'])
        self.assertTrue(result['omci_fake_ok_disabled_at_all_samples'])

    def test_first_fibre_refuses_to_arm_on_missing_or_unexpected_state(self):
        baseline = dict(health(1), loss_tx_inhibit=1, loss_gate_fault=0, optical_init_errno=0,
                        hg1_identity_staged=1, dis_journal_idle=1, omci_fake_ok_enabled=0)
        cases = [('loss_gate_fault', 1), ('dis_journal_idle', 0), ('omci_fake_ok_enabled', 1),
                 ('loss_tx_inhibit', 0), ('hg1_identity_staged', 0), ('dis_journal_idle', None),
                 ('onu_state', 7), ('los', 0), ('activation_ready', 0)]
        for key, bad in cases:
            with self.subTest(key=key, bad=bad), self.assertRaises(RuntimeError):
                sample = dict(baseline)
                if bad is None:
                    del sample[key]
                else:
                    sample[key] = bad
                try:
                    self.run_window([(0, sample)], first_fibre=True)
                finally:
                    self.assertNotIn('Observer armed', self.messages.getvalue())
                    self.assertFalse(self.result['window_completed'])
                    self.assertEqual(self.result['interruption_phase'], 'first_fibre_baseline')
                    info = self.result['first_fibre_readiness']
                    self.assertFalse(info['ready'])
                    if bad is None:
                        self.assertIn(key, info['missing'])
                    else:
                        self.assertEqual(info['unexpected'][key]['observed'], bad)

    def test_inventory_and_baseline_do_not_spend_the_armed_window(self):
        result = self.run_window([(3, health())] + [(0, health())] * 4, before=25, after=9, hold=8)
        self.assertEqual(self.inventory_start, [0, 38])
        self.assertEqual(self.sample_start, [25, 30, 32, 34, 36])
        self.assertEqual(result['endpoint_gap_s'], 2)
        self.assertTrue(result['window_completed'] and result['endpoint_covered'])
        self.assertEqual(result['final_observed_o5_s'], 8)
        self.assertTrue(result['final_o5_sustained'])

    def test_sample_received_after_deadline_does_not_supply_o5_counters_or_mark(self):
        frames = [(0, health())] * 4 + [(4, health(state=1, data=15, replies=8))]
        result = self.run_window(frames, hold=7)
        self.assertEqual(result['capture'], 'completed')
        self.assertFalse(result['sampled_o1'])
        self.assertFalse(result['omci_reply_attempts_observed'])
        self.assertFalse(result['data_gem_install_mark_observed'])
        self.assertEqual(result['last_observed_o5_s'], 6)
        self.assertIsNone(result['final_o5_sustained'])
        self.assertFalse(result['endpoint_covered'])
        self.assertEqual(result['endpoint_gap_s'], 4)

    def test_deadline_timeout_cannot_fill_a_wide_gap(self):
        frames = [(0, health()), (8, TimeoutError('sampling budget expired'))]
        result = self.run_window(frames)
        self.assertTrue(result['window_completed'])
        self.assertFalse(result['endpoint_covered'])
        self.assertEqual(result['endpoint_gap_s'], 10)
        self.assertIsNone(result['final_o5_sustained'])

    def test_management_disconnect_invalidates_endpoint_but_retains_observed_hold(self):
        with self.assertRaises(ConnectionError):
            self.run_window([(0, health())] * 4 + [(0.5, ConnectionError())])
        result = self.result
        self.assertEqual(result['interruption_phase'], 'window')
        self.assertEqual(result['interruption_elapsed_s'], 8.5)
        self.assertTrue(result['last_observed_o5_sustained'])
        self.assertEqual(result['longest_observed_o5_s'], 6)
        self.assertIsNone(result['final_o5_sustained'])
        self.assertFalse(result['window_completed'])

    def test_inventory_disconnect_after_window_keeps_endpoint(self):
        with self.assertRaises(ConnectionError):
            self.run_window([(0, health())] * 5, after=ConnectionError())
        result = self.result
        self.assertEqual(result['capture'], 'interrupted')
        self.assertEqual(result['interruption_phase'], 'mib_after')
        self.assertTrue(result['window_completed'] and result['endpoint_covered'])
        self.assertTrue(result['final_o5_sustained'])
        self.assertNotIn('mib_after', result)

    def test_failure_before_arming_has_no_observed_state(self):
        with self.assertRaises(ConnectionError):
            self.run_window([], before=ConnectionError())
        self.assertEqual(self.result['interruption_phase'], 'mib_before')
        self.assertIsNone(self.result['interruption_elapsed_s'])
        self.assertIsNone(self.result['sampled_o5'])
        self.assertIsNone(self.result['final_o5_sustained'])

    def test_only_a_new_in_window_install_mark_is_attributable(self):
        for values, baseline, expected in [
            ([23, 23], True, None), ([23, 84], True, True), ([None, 23], None, None),
            ([0, 0], False, False), ([0, None, 23], False, True), ([None], None, None),
        ]:
            with self.subTest(values=values):
                observation = obs.Observation(4, 5)
                for at, value in enumerate(values):
                    observation.add(at, health(data=value), [])
                result = observation.report()
                self.assertIs(result['data_gem_install_mark_at_baseline'], baseline)
                self.assertIs(result['data_gem_install_mark_observed'], expected)

    def test_baseline_alone_cannot_cover_the_endpoint(self):
        result = self.run_window([(0, health())], duration=10, interval=10)
        self.assertTrue(result['window_completed'])
        self.assertFalse(result['endpoint_covered'])
        self.assertIsNone(result['final_o5_sustained'])

    def test_traffic_across_missing_readings_and_counter_resets(self):
        for counts, expected, regressions, increase in [
            ([100, 100, 2, 2], None, ['rx_packets'], 0),
            ([100, 101, 2, 2], True, ['rx_packets'], 1),
            ([100, 100, 2, 5], True, ['rx_packets'], 3),
            ([100, None, 106], True, [], 6),
            ([100, None, 100], None, [], 0),
            ([100, 100, 100], False, [], 0),
        ]:
            with self.subTest(counts=counts):
                observation = obs.Observation(4, 5)
                for when, n in enumerate(counts):
                    values = health()
                    if n is not None:
                        values['rx_packets'] = n
                    observation.add(when, values, [])
                result = observation.report()
                self.assertIs(result['wan_netdev_downstream_frames_observed'], expected)
                self.assertEqual(result['counter_regressions'], regressions)
                self.assertEqual(result['counter_increases']['rx_packets'], increase)

    def test_changed_driver_lifetime_mark_breaks_o5_with_equal_loss_counts(self):
        observation = obs.Observation(4, 5)
        for when, mark in [(0, 85), (2, 85), (4, 85), (6, None), (8, 900), (10, 900)]:
            values = health()
            if mark is not None:
                values['o5_ms'] = mark
            observation.add(when, values, [])
        result = observation.report()
        self.assertEqual(result['longest_observed_o5_s'], 6)
        self.assertEqual(result['last_observed_o5_s'], 2)
        self.assertFalse(result['final_o5_sustained'])

    def test_counter_totals_do_not_cross_confirmed_driver_lifetimes(self):
        observation = obs.Observation(4, 5)
        for when, o5, data, rx in [(0, 85, 15, 50), (1, 85, 15, 50),
                                    (2, 98, None, 500), (3, 98, 20, 500)]:
            observation.add(when, dict(health(data=data), o5_ms=o5, rx_packets=rx), [])
        result = observation.report()
        self.assertEqual(result['driver_lifetime_changes_observed'], 1)
        self.assertIsNone(result['wan_netdev_downstream_frames_observed'])
        self.assertEqual(result['counter_increases']['rx_packets'], 0)
        observation.add(4, dict(health(data=20), o5_ms=98, rx_packets=501), [])
        self.assertTrue(observation.report()['wan_netdev_downstream_frames_observed'])

    def test_watchdog_closure_is_distinct_from_remote_disconnect(self):
        client = MagicMock()
        channel = client.get_transport.return_value.open_session.return_value.__enter__.return_value
        channel.exec_command.side_effect = EOFError()
        with patch.object(obs.threading, 'Timer') as timer:
            with self.assertRaises(EOFError):
                obs.run(client, obs.SAMPLE)
            timer.side_effect = lambda delay, callback: SimpleNamespace(start=callback, cancel=lambda: None)
            with self.assertRaises(TimeoutError):
                obs.run(client, obs.SAMPLE)

    def test_slow_receipt_and_rounding_do_not_supply_missing_hold_time(self):
        observation = obs.Observation(4, 5)
        observation.add(0, health(), [])
        observation.add(4.0002, health(), [], started=3.9999)
        self.assertFalse(observation.report()['final_o5_sustained'])
        self.assertAlmostEqual(observation.report()['final_observed_o5_s'], 3.9999)


if __name__ == '__main__':
    unittest.main()
