#!/usr/bin/env python3
"""Supervise one bounded GLM deliverable at maximum effort; reject truncated output."""
import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import re
import signal
import subprocess
import time

ROOT = Path(__file__).resolve().parent
BINARY = '/home/anyelo/.opencode/bin/opencode'


def quota_rejection(line):
    """Classify only this process's explicit provider stream-error log."""
    markers = ('level=ERROR', 'message="stream error"',
               'providerID=opencode-go', 'modelID=glm-5.3',
               'AI_APICallError: OpenCode Go usage limit reached')
    if not all(marker in line for marker in markers):
        return None
    reset = re.search(r'resets in ([0-9hdm ,]+)\)', line)
    return dict(kind='provider_usage_quota',
                reset_after_reported=reset.group(1) if reset else None)


def wait_child(child, error_path, receipt_path, report, interval=0.5):
    """Allow normal reasoning/retries; stop an explicit quota rejection."""
    offset = 0
    pending = ''
    while True:
        code = child.poll()
        with error_path.open('rb') as f:
            f.seek(offset)
            chunk = f.read(65536)
            offset += len(chunk)
        pending += chunk.decode('utf-8', errors='replace')
        lines = pending.splitlines(keepends=True)
        pending = ''
        if lines and not lines[-1].endswith(('\n', '\r')):
            pending = lines.pop()
            if code is not None:
                lines.append(pending)
                pending = ''
        for line in lines:
            rejection = quota_rejection(line)
            if rejection:
                report['provider_rejection'] = rejection
                report['rejection_detected_utc'] = datetime.datetime.now(datetime.timezone.utc).isoformat()
                report['status'] = 'PROVIDER_QUOTA_REJECTED'
                receipt_path.write_text(json.dumps(report, indent=2) + '\n')
                if child.poll() is None:
                    try:
                        child.terminate()
                    except ProcessLookupError:
                        pass
                try:
                    return child.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    child.kill()
                    return child.wait()
        pending = pending[-65536:]
        if code is not None and not chunk:
            return code
        time.sleep(interval)


def assess(rows, exit_code, parse_error=False, provider_rejection=False):
    finishes = [x.get('part', {}).get('reason') for x in rows if x.get('type') == 'step_finish']
    last_start = max((i for i, x in enumerate(rows) if x.get('type') == 'step_start'), default=-1)
    last_finish = max((i for i, x in enumerate(rows) if x.get('type') == 'step_finish'), default=-1)
    final = '\n\n'.join(x.get('part', {}).get('text', '')
                        for x in rows[last_start + 1:last_finish] if x.get('type') == 'text')
    truncated = 'length' in finishes
    error_event = any(x.get('type') == 'error' for x in rows)
    unfinished_tail = any(x.get('type') in ('step_start', 'text', 'tool_use')
                          for x in rows[last_finish + 1:])
    complete = (exit_code == 0 and not parse_error and not truncated and not error_event and not provider_rejection
                and not unfinished_tail and last_finish > last_start
                and bool(final.strip()) and bool(finishes) and finishes[-1] == 'stop')
    status = 'COMPLETE_PENDING_REVIEW' if complete else 'TRUNCATED' if truncated else 'INCOMPLETE'
    return status, finishes, final


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--name', required=True)
    parser.add_argument('--brief', required=True, type=Path)
    parser.add_argument('--message', required=True)
    parser.add_argument('--session')
    parser.add_argument('--source', action='append', default=[], type=Path,
                        help='Attach a small, explicitly selected source file; may be repeated')
    args = parser.parse_args()
    if not re.fullmatch(r'[a-z0-9][a-z0-9-]{0,95}', args.name):
        parser.error('Use a unique short run name containing lowercase letters, digits and hyphens')
    brief = args.brief.resolve()
    brief.relative_to(ROOT)
    if not brief.is_file():
        parser.error('Brief must be an existing local file')
    inputs = [brief] + [p.resolve() for p in args.source]
    fingerprints = []
    for path in inputs:
        path.relative_to(ROOT)
        if not path.is_file() or path.stat().st_size > 131072:
            parser.error('Each input must be an existing local file of at most 128 KiB')
        raw = path.read_bytes()
        fingerprints.append(dict(path=str(path.relative_to(ROOT)), bytes=len(raw),
                                 sha256=hashlib.sha256(raw).hexdigest()))
    if sum(x['bytes'] for x in fingerprints) > 524288:
        parser.error('Split this task: selected inputs exceed 512 KiB')
    base = ROOT / 'runs' / args.name
    paths = {suffix: base.with_suffix(suffix) for suffix in ('.jsonl', '.stderr', '.receipt.json', '.final.txt')}
    if any(p.exists() for p in paths.values()):
        parser.error('Run names cannot be reused or overwrite earlier evidence')
    config = json.loads((ROOT / 'opencode.json').read_text())
    assert config['provider']['opencode-go']['models']['glm-5.3']['options']['reasoningEffort'] == 'max'
    assert config['agent']['hg1-re']['variant'] == 'max'
    command = [BINARY, 'run', args.message, '--pure', '--format', 'json', '--variant', 'max',
               '--model', 'opencode-go/glm-5.3', '--agent', 'hg1-re',
               '--print-logs', '--log-level', 'ERROR']
    if args.session:
        command += ['--session', args.session]
    else:
        command += ['--title', args.name]
    command += ['--file'] + [str(p.relative_to(ROOT)) for p in inputs]
    os.umask(0o077)
    report = dict(status='RUNNING', started_utc=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                  model='opencode-go/glm-5.3', effort='max', output_token_max=131072,
                  brief=str(brief.relative_to(ROOT)), reused_session=args.session,
                  inputs=fingerprints)
    env = dict(os.environ, OPENCODE_EXPERIMENTAL_OUTPUT_TOKEN_MAX='131072')
    with paths['.jsonl'].open('xb') as output, paths['.stderr'].open('xb') as error:
        child = subprocess.Popen(command, cwd=ROOT, env=env, stdout=output, stderr=error)
        report['pid'] = child.pid
        paths['.receipt.json'].write_text(json.dumps(report, indent=2) + '\n')
        def forward(number, frame):
            child.send_signal(number)
        for number in (signal.SIGINT, signal.SIGTERM):
            signal.signal(number, forward)
        code = wait_child(child, paths['.stderr'], paths['.receipt.json'], report)
    rows = []
    parse_error = False
    for line in paths['.jsonl'].read_text().splitlines():
        try:
            rows.append(json.loads(line))
        except json.JSONDecodeError:
            parse_error = True
    status, finishes, final = assess(rows, code, parse_error, bool(report.get('provider_rejection')))
    report.update(status=status,
                  exit_code=code, finish_reasons=finishes, session_ids=sorted({x['sessionID'] for x in rows if 'sessionID' in x}),
                  final_text_bytes=len(final.encode()), completed_utc=datetime.datetime.now(datetime.timezone.utc).isoformat())
    if status == 'COMPLETE_PENDING_REVIEW':
        paths['.final.txt'].write_text(final + '\n')
    else:
        report['next_action'] = ('Keep maximum effort. Retry only after the provider quota resets; no account or billing change is authorized by this launcher.'
                                if report.get('provider_rejection') else
                                'Keep maximum effort. Review the reason, split the deliverable and start a smaller fresh task; never accept partial code.')
    paths['.receipt.json'].write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))
    raise SystemExit(0 if status == 'COMPLETE_PENDING_REVIEW' else 2)


if __name__ == '__main__':
    main()
