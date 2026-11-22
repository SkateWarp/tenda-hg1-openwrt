"""Offline tests for first-fibre observation, including the on-board AWK filters."""
from io import BytesIO
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import MagicMock

import observe_fibre as obs


def reduced(program,text):
    return subprocess.run(['awk',program],input=text,text=True,check=True,capture_output=True).stdout


def metrics(state=1,los=1,lost=0,reply=0,rx=0,tx=0):
    return dict(onu_state=state,los=los,o5_lost=lost,driver_ready=1,activation_ready=1,
                init_error=0,nic_reset_pending=0,omci_fake_ok_replies=0,
                reply_attempts=reply,rx_packets=rx,tx_packets=tx,event_ring=1,data_ms=0)


class FibreTest(unittest.TestCase):
    def test_shell_sample_only_transfers_numeric_allowlist(self):
        with tempfile.TemporaryDirectory() as folder:
            root=Path(folder)
            (root/'gpon_health').write_text('subscriber: PRIVATE\n'+'\n'.join(
                '%s: %s'%(k,v) for k,v in metrics().items()))
            (root/'gpon_timing').write_text('omci_turnaround_us n=2 max=3 sum=6\ndata_ms 10\nPRIVATE 12\n')
            (root/'gpon_log').write_text('[    3.012345] luna-gpon: ONU state O2 -> O3\n'
                                         '[    3.012345] luna-gpon: ONU state O2 -> O4 PRIVATE\n')
            for key in obs.NET_KEYS:
                (root/key).write_text('3\n')
            cmd=obs.SAMPLE.replace('/proc/',folder+'/').replace('/sys/class/net/gpon0/statistics/',folder+'/')
            out=subprocess.run(['/bin/sh','-c',cmd],text=True,capture_output=True,check=True).stdout
            self.assertNotIn('PRIVATE',out)
            values,events=obs.sample(out)
            self.assertEqual(values['reply_attempts'],2)
            self.assertEqual(values['data_ms'],10)
            self.assertEqual(values['rx_packets'],3)
            self.assertEqual(events,[(3012345,2,3)])

    def test_class_filter_excludes_instances_attributes_and_incomplete_totals(self):
        data=('ME 256 instance 17 (0x0011) source=native\n  attribute 1 value=PRIVATE\n'
              'ME 268 instance 5123 (0x1403) source=native\nME 268 instance 5684 (0x1634) source=native\n'
              '# enumeration=complete instances=3 upload_rows_dropped=0 value_generation_start=5\n')
        out=reduced(obs.CLASS_AWK,data)
        for private in ('PRIVATE','5123','0x','value_generation','5684'):
            self.assertNotIn(private,out)
        self.assertEqual(obs.class_counts(0,out)['instances_by_class'],{256:1,268:2})
        self.assertFalse(obs.class_counts(0,out.replace('instances 3','instances 4'))['complete'])
        self.assertFalse(obs.class_counts(1,out)['instances_by_class'])

    def test_state_history_and_counter_attribution(self):
        o=obs.Observation(4,3)
        history=[(100,4,5)]
        o.add(0,metrics(),history)
        for now,before,after in [(2,1,2),(4,2,3),(6,3,4),(8,4,5)]:
            history.append((100+now,before,after))
            o.add(now,metrics(after,0),history)
        o.add(10,metrics(5,0,reply=8,rx=9,tx=3),history)
        o.add(12,metrics(5,0,reply=8,rx=10,tx=5),history)
        got=o.report()
        self.assertTrue(got['final_o5_sustained'])
        self.assertTrue(got['omci_reply_attempts_observed'])
        self.assertEqual(got['counter_increases']['rx_packets'],10)
        self.assertEqual(len(got['driver_transitions_since_baseline']),4)
        self.assertEqual(got['individual_gem_packet_counters'],'unavailable')
        self.assertFalse(got['data_gem_install_mark_observed'])
        self.assertTrue(got['wan_netdev_upstream_submissions_observed'])

    def test_loss_between_samples_and_gaps_restart_sustained_interval(self):
        o=obs.Observation(4,3)
        for now in (0,2,4):
            o.add(now,metrics(5,0,reply=8),[])
        o.add(6,metrics(5,0,reply=8),[(200,5,2),(201,2,5)])
        self.assertEqual(o.report()['final_observed_o5_s'],0)
        o.add(8,metrics(5,0,lost=1,reply=8),[])
        self.assertEqual(o.report()['final_observed_o5_s'],0)
        o.add(10,metrics(5,0,lost=1,reply=8),[])
        o.add(15,metrics(5,0,lost=1,reply=1),[])
        report=o.report()
        self.assertFalse(report['final_o5_sustained'])
        self.assertFalse(report['omci_reply_attempts_observed'])
        self.assertEqual(report['counter_regressions'],['reply_attempts'])
        o.add(17,metrics(5,1,lost=1,reply=1),[])
        self.assertEqual(o.report()['final_observed_o5_s'],0)


    def test_missing_optional_inputs_are_unknown_and_old_events_stay_historical(self):
        session = obs.Observation(4, 3)
        minimal = {k: v for k, v in metrics().items() if k in obs.HEALTH}
        session.add(0, minimal, [])
        session.add(2, dict(minimal, event_ring=1), [(1, 4, 5)])
        result = session.report()
        self.assertIsNone(result['omci_reply_attempts_observed'])
        self.assertIsNone(result['wan_netdev_downstream_frames_observed'])
        self.assertIsNone(result['data_gem_install_mark_observed'])
        self.assertEqual(result['driver_transitions_since_baseline'], [])

    def test_ssh_command_has_a_byte_limit_and_does_not_expose_stderr(self):
        client = MagicMock()
        channel = client.get_transport.return_value.open_session.return_value.__enter__.return_value
        def load(data):
            stream = BytesIO(data)
            channel.recv_ready.side_effect = lambda: stream.tell() < len(data)
            channel.recv.side_effect = stream.read
            channel.eof_received = True
            channel.recv_exit_status.return_value = 0
        load(b'rx_packets 30\n')
        self.assertEqual(obs.run(client, obs.SAMPLE), (0, 'rx_packets 30\n'))
        self.assertTrue(channel.exec_command.call_args.args[0].endswith('2>/dev/null'))
        load(b'9' * (256*1024 + 1))
        with self.assertRaises(ValueError):
            obs.run(client, obs.SAMPLE)


if __name__=='__main__':
    unittest.main()
