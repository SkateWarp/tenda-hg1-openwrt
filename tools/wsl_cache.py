#!/usr/bin/env python3
"""Keep verification caches in an ext4 image on a selected Windows drive."""
import argparse
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys


def root_command(*command):
    distro = os.environ.get('WSL_DISTRO_NAME')
    if not distro:
        raise ValueError('Creating or mounting this cache requires WSL')
    return subprocess.run([
        '/mnt/c/Windows/System32/wsl.exe', '--distribution', distro,
        '--user', 'root', '--exec', *map(str, command)],
        check=True, capture_output=True, timeout=300)


def mounted_image(image, directory):
    result = subprocess.run(['findmnt', '--json', '--mountpoint', str(directory),
                             '--output', 'SOURCE,FSTYPE,TARGET'],
                            capture_output=True, text=True, timeout=10)
    if result.returncode == 1:
        return None
    result.check_returncode()
    mounts = json.loads(result.stdout)['filesystems']
    if len(mounts) != 1:
        raise ValueError('Ambiguous cache mount')
    mount = mounts[0]
    device = Path(mount['source']).name
    if (mount['fstype'] != 'ext4' or not re.fullmatch(r'loop[0-9]+', device) or
            Path(mount['target']).resolve() != directory):
        raise ValueError('The cache directory is mounted from another filesystem')
    backing = Path('/sys/class/block') / device / 'loop/backing_file'
    actual = Path('/' + backing.read_text().strip().lstrip('/')).resolve()
    if actual != image:
        raise ValueError('The cache mount uses another backing image')
    usage = os.statvfs(directory)
    return {'status': 'MOUNTED', 'image': str(image), 'mountpoint': str(directory),
            'device': mount['source'], 'filesystem': 'ext4',
            'available_bytes': usage.f_bavail * usage.f_frsize,
            'scope': 'Only cache writes below this verified mount use the selected backing image. Other WSL writes still use the distribution disk.'}


def empty_directory(directory):
    if directory.is_symlink():
        raise ValueError('Cache mountpoint must not be a symlink')
    if directory.exists() and (not directory.is_dir() or any(directory.iterdir())):
        raise ValueError('Refusing to hide existing files below the mountpoint')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('create', 'mount', 'status', 'prepare'))
    parser.add_argument('--image', type=Path, required=True)
    parser.add_argument('--mountpoint', type=Path, required=True)
    parser.add_argument('--size-gib', type=int, default=16)
    parser.add_argument('--name', help='New source-cache directory name for prepare')
    args = parser.parse_args()
    if args.size_gib < 12 or args.size_gib > 128:
        parser.error('size-gib must be between 12 and 128')
    if args.action == 'prepare' and (not args.name or not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._-]*', args.name)):
        parser.error('prepare requires a simple directory name')
    # Reject a link before resolving it; never format through a supplied link.
    if args.image.is_symlink() or args.mountpoint.is_symlink():
        parser.error('image and mountpoint must not be symlinks')
    image, directory = args.image.resolve(), args.mountpoint.resolve()
    try:
        drive = re.fullmatch(r'/mnt/([a-z])/.+', str(image))
        if not drive:
            raise ValueError('Place the image on a Windows drive mounted under /mnt')
        if args.action == 'create':
            if image.exists():
                raise ValueError('Cache image already exists; it will not be reformatted')
            empty_directory(directory)
            if mounted_image(image, directory):
                raise ValueError('Cache mountpoint is already in use')
            image.parent.mkdir(parents=True, exist_ok=True)
            usage = os.statvfs(image.parent)
            if usage.f_bavail * usage.f_frsize < (args.size_gib + 8) * 1024 ** 3:
                raise ValueError('Backing drive needs image capacity plus 8 GiB free')
            with image.open('xb') as stream:
                windows_path = subprocess.check_output(['wslpath', '-w', str(image)], text=True).strip()
                # Mark the new empty file sparse before extending it. This
                # avoids zero-filling a large Windows file during formatting.
                subprocess.run(['/mnt/c/Windows/System32/fsutil.exe', 'sparse', 'setflag', windows_path],
                               check=True, capture_output=True, timeout=15)
                stream.truncate(args.size_gib * 1024 ** 3)
            # -F is limited to the new file just created exclusively above.
            root_command('/usr/sbin/mkfs.ext4', '-q', '-F', '-E',
                         'nodiscard,lazy_itable_init=1,lazy_journal_init=1',
                         '-L', 'hg1-work-cache', image)
        if args.action in ('create', 'mount', 'prepare'):
            if not image.is_file() or not stat.S_ISREG(image.stat().st_mode):
                raise ValueError('Cache image must be a regular file')
            if mounted_image(image, directory) is None:
                empty_directory(directory)
                directory.mkdir(parents=True, exist_ok=True, mode=0o700)
                root_command('/usr/bin/mount', '-t', 'ext4', '-o', 'loop,noatime', image, directory)
                root_command('/usr/bin/chown', f'{os.getuid()}:{os.getgid()}', directory)
                root_command('/usr/bin/chmod', '700', directory)
        report = mounted_image(image, directory)
        if report is None:
            raise ValueError('Cache is not mounted; refusing to treat the distribution disk as the cache')
        if args.action == 'prepare':
            destination = directory / args.name
            if destination.exists() or destination.is_symlink():
                raise ValueError('Source destination already exists; it will not be overwritten')
            repository = Path(__file__).resolve().parents[1]
            for backing_drive in sorted({'C', drive.group(1).upper()}):
                subprocess.run([sys.executable, '-s', str(repository / 'tools/check_host_space.py'),
                                str(directory), '--wsl-host-drive', backing_drive, '--minimum-gib', '8'],
                               check=True, capture_output=True, timeout=30)
            subprocess.run([sys.executable, '-s', str(repository / 'prepare.py'), str(destination)],
                           check=True, timeout=600)
            report = mounted_image(image, directory)
            if report is None:
                raise ValueError('Cache mount disappeared during source preparation')
            report.update(status='PREPARED', source_tree=str(destination))
        print(json.dumps(report, indent=2))
        return 0
    except (OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
        print(json.dumps({'status': 'ERROR', 'error': str(error)}, indent=2))
        return 1


if __name__ == '__main__':
    raise SystemExit(main())
