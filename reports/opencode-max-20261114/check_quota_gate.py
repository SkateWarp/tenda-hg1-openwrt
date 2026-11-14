#!/usr/bin/env python3
"""Exercise quota handling locally with fake child processes; no model calls."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
from run_glm import assess, quota_rejection, wait_child

LOG = ('timestamp=2026-11-14T14:11:50Z level=ERROR message="stream error" '
       'providerID=opencode-go modelID=glm-5.3 '
       'error.error="AI_APICallError: OpenCode Go usage limit reached '
       '(5-hour, resets in 2h 52m)."\n')


def main():
    assert quota_rejection(LOG) == dict(kind='provider_usage_quota', reset_after_reported='2h 52m')
    for line in (LOG.replace('level=ERROR', 'level=INFO'),
                 LOG.replace('modelID=glm-5.3', 'modelID=other'),
                 LOG.replace('providerID=opencode-go', 'providerID=other'),
                 'The prompt mentions OpenCode Go usage limit reached\n',
                 LOG.replace('OpenCode Go usage limit reached (5-hour, resets in 2h 52m).',
                             'Cannot connect to API: The socket connection was closed unexpectedly.')):
        assert quota_rejection(line) is None
    complete = [{'type': 'step_start'}, {'type': 'text', 'part': {'text': 'A local test result.'}},
                {'type': 'step_finish', 'part': {'reason': 'stop'}}]
    assert assess(complete, 0)[0] == 'COMPLETE_PENDING_REVIEW'
    assert assess(complete, 0, provider_rejection=True)[0] == 'INCOMPLETE'
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        for name, message, expected_quota in (('quota', LOG, True),
                                              ('retry', LOG.replace('OpenCode Go usage limit reached', 'Transient socket closure'), False)):
            error = root / (name + '.stderr')
            receipt = root / (name + '.json')
            report = dict(status='RUNNING')
            code = ('import sys,time; s=' + repr(message) + '; '
                    'sys.stderr.write(s[:80]); sys.stderr.flush(); time.sleep(.04); '
                    'sys.stderr.write(s[80:]); sys.stderr.flush(); time.sleep(.5)')
            with error.open('wb') as f:
                child = subprocess.Popen([sys.executable, '-c', code], stderr=f)
                result = wait_child(child, error, receipt, report, interval=.01)
            assert child.poll() is not None
            if expected_quota:
                assert result < 0 and report['provider_rejection']['kind'] == 'provider_usage_quota'
                assert json.loads(receipt.read_text())['status'] == 'PROVIDER_QUOTA_REJECTED'
            else:
                assert result == 0 and 'provider_rejection' not in report and not receipt.exists()
    print(json.dumps(dict(status='PASS',classification_cases=6,completion_veto_cases=2,local_process_cases=2,
                         network_calls=0,model_calls=0,partial_log_line=True,
                         quota_child_terminated=True,transient_retry_preserved=True)))


if __name__ == '__main__':
    main()
