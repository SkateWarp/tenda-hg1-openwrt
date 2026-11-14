#!/usr/bin/env python3
"""Run a local check with finite output/time, retaining the first output bytes."""
import argparse
import json
import os
from pathlib import Path
import selectors
import signal
import subprocess
import time


def run(command, seconds=15, limit=65536):
    started = time.monotonic()
    child = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                             start_new_session=True)
    selector = selectors.DefaultSelector()
    selector.register(child.stdout, selectors.EVENT_READ)
    output = bytearray()
    stopped = None
    while selector.get_map():
        if time.monotonic() - started > seconds and stopped is None:
            stopped = 'timeout'
            os.killpg(child.pid, signal.SIGKILL)
        for key, _ in selector.select(0.05):
            data = os.read(key.fileobj.fileno(), 4096)
            if not data:
                selector.unregister(key.fileobj)
                continue
            output.extend(data[:max(0, limit - len(output))])
            if len(output) >= limit and stopped is None:
                stopped = 'output_limit'
                os.killpg(child.pid, signal.SIGKILL)
    code = child.wait()
    child.stdout.close()
    selector.close()
    return dict(command=command, exit_code=code, stopped=stopped,
                elapsed_seconds=round(time.monotonic() - started, 3),
                output=output.decode('utf-8', 'replace'))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--report', required=True, type=Path)
    parser.add_argument('--seconds', type=float, default=15)
    parser.add_argument('command', nargs=argparse.REMAINDER)
    args = parser.parse_args()
    result = run(args.command, args.seconds)
    args.report.write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps({**result, 'output': result['output'][:1800]}, indent=2))
    raise SystemExit(0 if result['exit_code'] == 0 and not result['stopped'] else 1)
