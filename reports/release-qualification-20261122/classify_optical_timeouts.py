#!/usr/bin/env python3
"""Count optical diagnostics in a kernel log or in each boot after sysupgrade.

A report line can describe a failure already logged by another call site. The
number of distinct incidents is unknown whenever positive timeout evidence exists.
"""
import argparse
import json
import re
import sys
from pathlib import Path

MESSAGE = re.compile(r'^(?:<\d+>)?(?:\[\s*\d+(?:\.\d+)?\]\s*)?luna-gpon:\s*(.+?)\s*$')
RETRY = re.compile(r'^HG1 optical (recovery )?cold restart initial=(-?\d+) result=(-?\d+)$')
STAGE = re.compile(r'^HG1 optical timeout during [^:]+: .+')
WAIT = re.compile(r'^PON_IPSTS_US\.PONIC_INITRDY not set after \d+us; proceeding$')
READY = re.compile(r'^PON_IPSTS_US\.PONIC_INITRDY ready after \d+us$')
TIMEOUT = re.compile(r'\bETIMEDOUT\b|(?<![\w-])-145(?![\w.])', re.I)
OPTICAL = re.compile(r'\b(optics?|optical|BOSA|RTL8290B|activation|PLOAM|PONIC_INITRDY)\b', re.I)
UBOOT = re.compile(r'^U-Boot \d+\.\d+\S*(?:\s|$)', re.M)


def classify(lines):
    counts = dict(driver_lines=0, staged_timeouts=0, other_optical_timeouts=0,
                  other_driver_timeout_lines=0, startup_retries=0, recovery_retries=0,
                  retry_reports_with_timeout=0, retry_succeeded=0, retry_failed=0,
                  timeout_lines=0, readiness_waits=0, readiness_confirmations=0,
                  waits_followed_by_readiness=0, trailing_waits=0)
    for line in lines:
        matched = MESSAGE.fullmatch(line.strip())
        if not matched:
            continue
        counts['driver_lines'] += 1
        body = matched[1]
        retry = RETRY.fullmatch(body)
        if retry:
            counts['recovery_retries' if retry[1] else 'startup_retries'] += 1
            initial, result = map(int, retry.group(2, 3))
            counts['retry_failed' if result else 'retry_succeeded'] += 1
            if -145 in (initial, result):
                counts['retry_reports_with_timeout'] += 1
                counts['timeout_lines'] += 1
        elif STAGE.fullmatch(body):
            counts['staged_timeouts'] += 1
            counts['timeout_lines'] += 1
        elif WAIT.fullmatch(body):
            counts['readiness_waits'] += 1
            counts['trailing_waits'] += 1
        elif READY.fullmatch(body):
            counts['readiness_confirmations'] += 1
            counts['waits_followed_by_readiness'] += counts['trailing_waits']
            counts['trailing_waits'] = 0
        elif TIMEOUT.search(body):
            if OPTICAL.search(body):
                counts['other_optical_timeouts'] += 1
                counts['timeout_lines'] += 1
            else:
                counts['other_driver_timeout_lines'] += 1
    counts['distinct_optical_timeout_incidents'] = None if counts['timeout_lines'] else 0
    return counts


def candidate_boots(text, data_size):
    # A truncated capture, a different uImage or an extra unknown boot cannot
    # silently be folded into an otherwise clean candidate sample.
    completed = re.search(r'^\S[^\n]*\bupgrade: Upgrade completed\s*$', text, re.M)
    if not completed:
        raise ValueError('Missing upgrade completion')
    after_upgrade = text[completed.end():]
    starts = [m.start() for m in UBOOT.finditer(after_upgrade)]
    if not starts:
        raise ValueError('Missing U-Boot banner')
    result = []
    for start, end in zip(starts, starts[1:] + [len(after_upgrade)]):
        segment = after_upgrade[start:end]
        patterns = (r'^U-Boot 2011\.12\.NA-svn198\b',
                    rf'^\s*Data Size:\s+{data_size} Bytes\b',
                    r'^Starting kernel \.\.\.', r'mount_root: switching to jffs2 overlay')
        remaining = segment
        for pat in patterns:
            match = re.search(pat, remaining, re.M)
            if not match:
                raise ValueError('Incomplete or unexpected candidate boot')
            remaining = remaining[match.end():]
        # Include messages from early kernel startup, before the JFFS2 mount.
        result.append(classify(segment.splitlines()))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', nargs='?', type=Path, help='log file (default: stdin)')
    parser.add_argument('--candidate-data-size', type=int,
                        help='split serial capture after upgrade; match U-Boot uImage payload bytes')
    args = parser.parse_args()
    text = args.log.read_text(errors='replace') if args.log else sys.stdin.read()
    if args.candidate_data_size is not None:
        if args.candidate_data_size <= 0:
            parser.error('expected a positive kernel data size')
        result = candidate_boots(text, args.candidate_data_size)
    else:
        result = classify(text.splitlines())
    print(json.dumps(result, indent=2, sort_keys=True))


if __name__ == '__main__':
    main()
