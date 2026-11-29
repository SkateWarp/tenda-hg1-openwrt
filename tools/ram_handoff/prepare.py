#!/usr/bin/env python3
"""Render the RAM userspace handoff for a signed HG1 diagnostic bundle."""
import argparse
import hashlib
import json
import lzma
from pathlib import Path
import re
import struct
import subprocess
import tempfile
import zlib

SIGNER = '5B074185254A4F547B19C097F4411AB23DA53EF2'
REQUIRED = {'init', 'bin/mount-profile', 'bin/inspect-profile'}


def digest(data):
    return hashlib.sha256(data).hexdigest()


def check_signature(bundle):
    with tempfile.TemporaryDirectory() as directory:
        gpg = ['gpg', '--batch', '--no-options', '--homedir', directory]
        subprocess.run([*gpg, '--import', bundle / 'release-signing-key.asc'],
                       check=True, capture_output=True)
        verified = subprocess.run(
            [*gpg, '--status-fd', '1', '--verify', bundle / 'SHA256SUMS.asc',
             bundle / 'SHA256SUMS'], capture_output=True, text=True, check=True)
    if not any(line.startswith('[GNUPG:] VALIDSIG ' + SIGNER + ' ')
               for line in verified.stdout.splitlines()):
        raise ValueError('Unexpected diagnostic signing certificate')
    files = {}
    for line in (bundle / 'SHA256SUMS').read_text().splitlines():
        match = re.fullmatch(r'([0-9a-f]{64})  (.+)', line)
        if not match:
            raise ValueError('Malformed diagnostic manifest')
        checksum, name = match.groups()
        relative = Path(name)
        if relative.is_absolute() or '..' in relative.parts or name in files:
            raise ValueError('Invalid or duplicated manifest path')
        path = bundle / relative
        if not path.is_file() or path.is_symlink() or digest(path.read_bytes()) != checksum:
            raise ValueError('Diagnostic file differs from signed manifest: ' + name)
        files[name] = checksum
    return files


def cpio_files(data, start):
    """Read a newc archive in memory without extracting filenames."""
    position = start
    files = {}
    while data[position:position + 6] == b'070701':
        header = data[position + 6:position + 110]
        if not re.fullmatch(b'[0-9a-fA-F]{104}', header):
            return {}
        size = int(header[48:56], 16)
        namesize = int(header[88:96], 16)
        if namesize == 0 or namesize > 4096:
            return {}
        endname = position + 110 + namesize
        if endname > len(data) or data[endname - 1] != 0:
            return {}
        name = data[position + 110:endname - 1]
        if name == b'TRAILER!!!':
            return files
        payload = start + ((endname - start + 3) & ~3)
        if payload + size > len(data):
            return {}
        if name in (b'init', b'bin/mount-profile', b'bin/inspect-profile'):
            key = name.decode('ascii')
            if key in files:
                return {}
            files[key] = digest(data[payload:payload + size])
        position = start + ((payload + size - start + 3) & ~3)
    return {}


def initramfs_checksums(image):
    header = struct.unpack('>7I4B32s', image[:64])
    if (header[0], header[4:6], header[7:11]) != (
            0x27051956, (0x80000000, 0x80000000), (5, 5, 2, 3)):
        raise ValueError('Unexpected diagnostic uImage architecture or entry')
    if (header[1] != zlib.crc32(image[:4] + bytes(4) + image[8:64])
            or header[3] != len(image) - 64 or header[6] != zlib.crc32(image[64:])):
        raise ValueError('Invalid diagnostic uImage header or data checksum')
    data = lzma.decompress(image[64:], format=lzma.FORMAT_ALONE)
    matches = set()
    for match in re.finditer(b'070701', data):
        files = cpio_files(data, match.start())
        if files.keys() == REQUIRED:
            matches.add(tuple(sorted(files.items())))
    if len(matches) != 1:
        raise ValueError('Cannot identify unique embedded diagnostic helpers')
    return dict(matches.pop())


def prepare(bundle):
    files = check_signature(bundle)
    image_name = 'hg1-panel-readonly-ram.uimg'
    if image_name not in files or 'qualification.json' not in files:
        raise ValueError('Missing signed read-only diagnostic or qualification record')
    result = json.loads((bundle / 'qualification.json').read_text())
    if (result['status'] != 'OFFLINE_CHECKS_PASSED' or not result['nor_write_compiled_out']
            or result['image']['sha256'] != files[image_name]):
        raise ValueError('This handoff requires the checked read-only diagnostic image')
    embedded = initramfs_checksums((bundle / image_name).read_bytes())
    text = Path(__file__).with_name('handoff.sh.in').read_text()
    for key, placeholder in [('init', '@INIT@'), ('bin/inspect-profile', '@INSPECT@'),
                             ('bin/mount-profile', '@MOUNT@')]:
        text = text.replace(placeholder, embedded[key])
    cases = []
    profiles = result['payloads']
    for name in sorted(profiles):
        if not re.fullmatch(r'[a-z0-9]+(?:-[a-z0-9]+)*', name):
            raise ValueError('Invalid diagnostic profile name')
        relative = 'payloads/' + name + '.squashfs'
        if relative not in files or profiles[name]['padded']['sha256'] != files[relative]:
            raise ValueError('Missing signed payload for ' + name)
        cases.append('\t' + name + ') digest=' + files[relative] + ' ;;')
    if not cases:
        raise ValueError('No memory-backed filesystem was supplied')
    return text.replace('@PROFILE_CASES@', '\n'.join(cases))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('diagnostic', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    result = prepare(args.diagnostic.resolve()).encode('ascii')
    if args.output.exists():
        if args.output.read_bytes() != result:
            parser.error('the output already exists with different contents')
    else:
        with args.output.open('xb') as target:
            target.write(result)
    print(digest(result), args.output)


if __name__ == '__main__':
    main()
