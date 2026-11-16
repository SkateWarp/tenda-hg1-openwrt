#!/usr/bin/env python3
"""Check build storage, including an explicitly selected WSL backing drive."""
import argparse
import datetime
import json
import math
import os
from pathlib import Path
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('path', type=Path)
    parser.add_argument('--minimum-gib', type=float, default=8)
    parser.add_argument('--wsl-host-drive', choices=list('ABCDEFGHIJKLMNOPQRSTUVWXYZ'))
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    if not math.isfinite(args.minimum_gib) or args.minimum_gib <= 0:
        parser.error('minimum-gib must be a finite positive number')
    minimum = math.ceil(args.minimum_gib * 1024 ** 3)
    report = {'status': 'ERROR', 'checked_at_utc': datetime.datetime.now(datetime.timezone.utc).isoformat(),
              'minimum_free_bytes': minimum, 'filesystems': [],
              'scope': 'Pre-build available-space check. The WSL backing drive is supplied explicitly by the operator.'}
    try:
        path = args.path.resolve(strict=True)
        usage = os.statvfs(path)
        report['filesystems'].append({'path': str(path), 'available_bytes': usage.f_bavail * usage.f_frsize})
        if args.wsl_host_drive:
            powershell = '/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe'
            command = 'Get-PSDrive -Name ' + args.wsl_host_drive + ' | Select-Object Name,Free | ConvertTo-Json -Compress'
            result = subprocess.run([powershell, '-NoProfile', '-NonInteractive', '-Command', command],
                                    check=True, capture_output=True, timeout=20)
            drive = json.loads(result.stdout.decode('utf-8-sig'))
            if drive['Name'] != args.wsl_host_drive or not isinstance(drive['Free'], int) or drive['Free'] < 0:
                raise ValueError('invalid Windows drive response')
            report['filesystems'].append({'windows_drive': drive['Name'], 'available_bytes': drive['Free']})
        report['status'] = 'PASS' if all(v['available_bytes'] >= minimum for v in report['filesystems']) else 'INSUFFICIENT_SPACE'
    except (OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
    text = json.dumps(report, indent=2) + '\n'
    if args.output:
        args.output.write_text(text)
    print(text, end='')
    return 0 if report['status'] == 'PASS' else 1


if __name__ == '__main__':
    raise SystemExit(main())
