#!/usr/bin/env python3
"""Build locally with a verified E-backed target mount and free-space reserves."""
import argparse
import datetime
import json
import os
from pathlib import Path
import resource
import signal
import subprocess

from wsl_cache import mounted_image


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--target-dir', type=Path, required=True)
    parser.add_argument('--cache-image', type=Path, required=True)
    parser.add_argument('--cache-mount', type=Path, required=True)
    parser.add_argument('--source-host-drive', choices=('C', 'D', 'E', 'F'), required=True)
    parser.add_argument('--report-dir', type=Path, required=True)
    parser.add_argument('--jobs', type=int, default=8)
    parser.add_argument('--check-only', action='store_true')
    parser.add_argument('--require-build-root-cache', action='store_true',
                        help='Also require build_dir itself to be mounted from the verified cache')
    args = parser.parse_args()
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    source = args.source.resolve()
    target = args.target_dir.absolute()
    image = args.cache_image.resolve()
    cache = args.cache_mount.resolve()
    report = args.report_dir.resolve()
    if args.jobs < 1 or not (source / 'tools/tenda-hg1/build.py').is_file():
        parser.error('supply a source tree and positive job count')
    if source / 'build_dir' not in target.parents:
        parser.error('target-dir must be below the source build_dir')
    drive_parts = image.parts
    if len(drive_parts) < 4 or drive_parts[1] != 'mnt' or len(drive_parts[2]) != 1:
        parser.error('cache-image must be on a Windows drive under /mnt')
    report.mkdir(parents=True, exist_ok=False)
    checker = Path(__file__).with_name('check_host_space.py')

    def record(**fields):
        fields['at_utc'] = datetime.datetime.now(datetime.timezone.utc).isoformat()
        (report / 'job.json').write_text(json.dumps(fields, indent=2) + '\n')

    def check():
        result = {'at_utc': datetime.datetime.now(datetime.timezone.utc).isoformat()}
        try:
            mount = mounted_image(image, cache)
            if not mount:
                raise ValueError('cache image is not mounted')

            def cached_mount(directory):
                found = subprocess.run(['findmnt', '--json', '--mountpoint', str(directory),
                                        '--output', 'SOURCE,FSTYPE,TARGET'],
                                       check=True, capture_output=True, text=True, timeout=10)
                mounts = json.loads(found.stdout)['filesystems']
                if (len(mounts) != 1 or mounts[0]['fstype'] != 'ext4' or
                        mounts[0]['source'].split('[', 1)[0] != mount['device'] or
                        directory.is_symlink() or directory.stat().st_dev != cache.stat().st_dev):
                    raise ValueError(str(directory) + ' is not mounted from the verified cache')
                return mounts[0]

            result['target_mount'] = cached_mount(target)
            if args.require_build_root_cache:
                result['build_root_mount'] = cached_mount(source / 'build_dir')
            result['space'] = []
            for label, path, drive in (
                    ('source', source, args.source_host_drive),
                    ('target_cache', target, drive_parts[2].upper())):
                checked = subprocess.run(
                    ['python3', '-s', str(checker), str(path), '--minimum-gib', '8',
                     '--wsl-host-drive', drive], capture_output=True, text=True, timeout=25)
                item = {'label': label, 'exit_code': checked.returncode,
                        'report': json.loads(checked.stdout)}
                result['space'].append(item)
                if checked.returncode:
                    raise ValueError(label + ' free-space reserve is below 8 GiB')
            result['status'] = 'PASS'
        except (OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
            result.update(status='FAIL', error=str(error))
        with (report / 'space-history.jsonl').open('a') as log:
            log.write(json.dumps(result) + '\n')
        return result

    checked = check()
    if checked['status'] != 'PASS':
        record(status='REFUSED_GUARD', error=checked.get('error'), build_started=False)
        return 1
    if args.check_only:
        record(status='PASS_CHECK_ONLY', build_started=False)
        return 0
    record(status='RUNNING', check_interval_seconds=20, minimum_free_gib=8,
           worker_pid=os.getpid())
    aborted = None
    with (report / 'build-driver.log').open('wb') as log:
        child = subprocess.Popen(
            ['python3', '-s', 'tools/tenda-hg1/build.py', 'build', '--jobs', str(args.jobs)],
            cwd=source, stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
        while child.poll() is None:
            try:
                child.wait(timeout=20)
            except subprocess.TimeoutExpired:
                checked = check()
                if checked['status'] != 'PASS':
                    aborted = checked.get('error')
                    os.killpg(child.pid, signal.SIGTERM)
                    try:
                        child.wait(timeout=15)
                    except subprocess.TimeoutExpired:
                        os.killpg(child.pid, signal.SIGKILL)
                        child.wait()
                    break
    record(status='ABORTED_GUARD' if aborted else 'TERMINAL',
           error=aborted, exit_code=child.returncode)
    return 1 if aborted else child.returncode


if __name__ == '__main__':
    raise SystemExit(main())
