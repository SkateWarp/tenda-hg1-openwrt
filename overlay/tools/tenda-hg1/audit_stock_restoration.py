#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Audit local HG1 stock-restoration inputs without target or network access.

Reads archives and regular-file backups only. Produces metadata, never a
flashable image or commands. Does not export credentials or calibration.
"""
import argparse
import hashlib
import json
import lzma
from pathlib import Path
import re
import stat
import struct
import subprocess
import tarfile
import tempfile
import zlib


REPO = Path(__file__).resolve().parents[2]
PARTS = (
    ('boot', 0x000000, 0x040000), ('env', 0x040000, 0x002000),
    ('env2', 0x042000, 0x002000), ('config', 0x044000, 0x032000),
    ('k0', 0x076000, 0x140000), ('r0', 0x1b6000, 0x285000),
    ('k1', 0x43b000, 0x140000), ('r1', 0x57b000, 0x285000),
)
VERSION_FILES = ('etc/hardversion', 'etc/softversion', 'etc/version')
BOOT_VARS = ('sw_active', 'sw_commit', 'sw_tryactive', 'sw_version0', 'sw_version1')


def read(path):
    if not stat.S_ISREG(path.stat().st_mode):
        raise ValueError('input is not a regular file: ' + str(path))
    return path.read_bytes()


def sha(data):
    return hashlib.sha256(data).hexdigest()


def metadata(data):
    return {'bytes': len(data), 'sha256': sha(data)}


def uimage(data):
    if len(data) < 64:
        raise ValueError('short uImage')
    v = struct.unpack('>7I4B32s', data[:64])
    if v[0] != 0x27051956 or v[3] > len(data) - 64:
        raise ValueError('invalid uImage magic/extent')
    header = bytearray(data[:64])
    header[4:8] = bytes(4)
    payload = data[64:64 + v[3]]
    return {'payload_bytes': v[3], 'image_bytes': 64 + v[3],
            'timestamp_epoch': v[2], 'load': hex(v[4]), 'entry': hex(v[5]),
            'os': v[7], 'arch': v[8], 'type': v[9], 'compression': v[10],
            'header_crc_ok': zlib.crc32(header) == v[1],
            'payload_crc_ok': zlib.crc32(payload) == v[6],
            'trailing_bytes_erased': all(b == 255 for b in data[64 + v[3]:]),
            'name': v[11].split(b'\0')[0].decode('ascii')}


def rootfs(data, path, unsquashfs):
    if data[:4] != b'hsqs' or len(data) < 96:
        raise ValueError('invalid SquashFS')
    used = struct.unpack_from('<Q', data, 40)[0]
    if used > len(data) or used < 96:
        raise ValueError('invalid SquashFS extent')
    versions = {}
    for name in VERSION_FILES:
        result = subprocess.run([str(unsquashfs), '-cat', str(path), name],
                                check=True, stdout=subprocess.PIPE,
                                stderr=subprocess.PIPE)
        if len(result.stdout) > 512:
            raise ValueError('unexpected version file extent')
        versions[name] = result.stdout.decode('utf-8').strip()
    return {'bytes_used': used, 'version': versions,
            'last_4k_erased': data[-4096:] == b'\xff' * 4096,
            'zrv1_descriptor_magic': data[0x284000:0x284004] == b'ZRV1'}


def environment(data):
    if len(data) != 8192:
        raise ValueError('environment extent')
    entries = {}
    for entry in data[5:].split(b'\0'):
        if not entry:
            break
        key, value = entry.split(b'=', 1)
        entries[key.decode('ascii')] = value
    return {'crc_valid': struct.unpack('>I', data[:4])[0] == zlib.crc32(data[5:]),
            'redundancy_flag': data[4],
            'boot_selection': {key: entries[key].decode('ascii') for key in BOOT_VARS
                               if key in entries},
            'zrv_variable_names': sorted(key for key in entries if key.startswith('zrv_')),
            'has_legacy_ticket': 'zrv_legacy_ticket' in entries,
            'factory_reset_in_bootargs': b'rst2dfl=1' in entries.get('bootargs', b'')}


def public_config(path):
    data = read(path)
    result = {'path': str(path), **metadata(data),
              'format': 'text configuration export, not a raw config partition',
              'public_fields': {}}
    text = data.decode('ascii')
    for key, pattern in (('HARD_VERSION', r'v[0-9.]+'), ('DEVICE_TYPE', r'[0-9]+')):
        match = re.search(r'<Value\s+Name="' + key + r'"\s+Value="(' + pattern + r')"', text)
        if match:
            result['public_fields'][key] = match.group(1)
    return result


def audit(args):
    backup = args.migration / 'zrvboot'
    manifest = json.loads(read(args.zrvboot / 'config/install-rtl9602c-v1.3.1.json'))
    preflight = json.loads(read(backup / 'preflight.json'))
    checks = []

    def check(name, ok):
        checks.append({'name': name, 'pass': bool(ok)})

    images = {}
    records = []
    for i, (name, start, size) in enumerate(PARTS):
        path = backup / ('mtd%d-%s-before.bin' % (i, name))
        data = read(path)
        images[i] = data
        record = {'mtd': i, 'name': name, 'path': str(path), 'offset': hex(start),
                  'expected_bytes': size, **metadata(data),
                  'matches_historical_preflight': sha(data) == preflight['partition_hashes']['mtd%d' % i]}
        check('mtd%d_size_and_preflight' % i,
              len(data) == size and record['matches_historical_preflight'])
        if i in (1, 2):
            record['environment'] = environment(data)
            check('mtd%d_environment_crc' % i, record['environment']['crc_valid'])
        if i in (4, 6):
            record['uimage'] = uimage(data)
            check('mtd%d_uimage_crc' % i, record['uimage']['header_crc_ok'] and record['uimage']['payload_crc_ok'])
        if i in (5, 7):
            record['squashfs'] = rootfs(data, path, args.unsquashfs)
        records.append(record)
    boot = images[0]
    installed_path = backup / 'mtd0-boot-installed.bin'
    installed = read(installed_path)
    regions = {}
    for name, first, last in [('preloader', 0, 0x16050), ('prefix', 0, 0x28000),
                              ('stage2', 0x16050, 0x28000), ('tail', 0x28000, 0x40000)]:
        regions[name] = {'start': hex(first), 'end_exclusive': hex(last),
                         'sha256': sha(boot[first:last]),
                         'matches_manifest': sha(boot[first:last]) == manifest['stock_boot'][name],
                         'bytes_changed_in_installed': sum(a != b for a, b in zip(boot[first:last], installed[first:last]))}
        check('stock_boot_manifest_' + name, regions[name]['matches_manifest'])
    stage2 = uimage(boot[0x16050:0x28000])
    raw = lzma.decompress(boot[0x16090:0x16050 + stage2['image_bytes']], format=lzma.FORMAT_ALONE)
    raw_hash = '5e71e8219cec7a1d837b09467b30db4f747d901137d6e819a6ba2bef54dc435a'
    check('stock_boot_uimage_crc', stage2['header_crc_ok'] and stage2['payload_crc_ok'])
    check('stock_uboot_matches_pinned_vendor_payload', len(raw) == 183404 and sha(raw) == raw_hash)
    check('installed_boot_matches_manifest', sha(installed) == manifest['installed_boot_sha256'])
    check('installed_preloader_unchanged', installed[:0x16050] == boot[:0x16050])
    original22_path = args.firmware / 'FW tenda 2022/rootfs_original.bin'
    original22 = read(original22_path)
    check('bank_a_rootfs_exact_stock2022_copy', images[5] == original22)
    stock26_path = args.firmware / 'FW Tenda 2026/US_HG1V3.1re_300003069_en_TDE01_xpon.tar'
    tar_data = read(stock26_path)
    with tarfile.open(stock26_path, 'r') as tar:
        members = tar.getmembers()
        expected = {'fwu.sh', 'rootfs', 'uImage', 'fwu_ver', 'check_version.txt', 'md5.txt'}
        if len(members) != 6 or {m.name for m in members} != expected or not all(m.isfile() for m in members):
            raise ValueError('unexpected stock package members')
        package = {m.name: tar.extractfile(m).read() for m in members}
    md5 = {line.split()[1]: line.split()[0]
           for line in package['md5.txt'].decode('ascii').splitlines()}
    members = {name: {**metadata(data), 'listed_in_md5': name in md5,
                      'md5_matches': hashlib.md5(data).hexdigest() == md5[name] if name in md5 else None}
               for name, data in package.items()}
    check('stock2026_five_md5_members_match', len(md5) == 5 and all(members[name]['md5_matches'] for name in md5))
    kernel26 = uimage(package['uImage'])
    check('stock2026_kernel_uimage_crc', kernel26['header_crc_ok'] and kernel26['payload_crc_ok'])
    padded26 = {name: data + b'\xff' * (size - len(data))
                for name, size in [('uImage', 0x140000), ('rootfs', 0x285000)]
                for data in [package[name]] if len(data) <= size}
    check('stock2026_pair_fits_banks', len(padded26) == 2)
    check('bank_b_kernel_matches_padded_stock2026', images[6] == padded26['uImage'])
    check('bank_b_rootfs_is_different_from_stock2026', images[7] != padded26['rootfs'])
    with tempfile.TemporaryDirectory(prefix='hg1-stock-audit-') as td:
        path = Path(td) / 'rootfs'
        path.write_bytes(package['rootfs'])
        root26 = rootfs(package['rootfs'], path, args.unsquashfs)
    exports = [public_config(args.migration / name)
               for name in ('stock-config.bin', 'stock-hs-config.bin')]
    return {
        'schema': 1, 'offline_audit_pass': all(c['pass'] for c in checks),
        'restoration_executed': False, 'hardware_accessed': False,
        'ready_to_rewrite_boot': False,
        'scope': 'local regular files, host SquashFS reader; no target or network operations',
        'historical_partition_backups': records,
        'stock_boot_candidate': {'path': str(backup / 'mtd0-boot-before.bin'), **metadata(boot),
            'regions': regions, 'stage2_uimage': stage2,
            'decompressed_vendor_uboot': metadata(raw),
            'provenance': 'same-device pre-ZRVBoot-install backup, matching pinned installer regions and vendor payload; no vendor digital signature verified'},
        'installed_boot_reference': {'path': str(installed_path), **metadata(installed),
            'changed_4k_blocks': [hex(i) for i in range(0, 0x40000, 0x1000) if boot[i:i + 0x1000] != installed[i:i + 0x1000]],
            'note': 'historical approved ZRVBoot 1.3.1 readback; does not establish current flash contents'},
        'stock2022_candidate': {'kernel_backup_mtd': 4, 'rootfs_backup_mtd': 5,
            'rootfs_reference': {'path': str(original22_path), **metadata(original22)},
            'complete_pair_available': True, 'two_stock_banks_archived': False,
            'assessment': 'bank A pair has valid kernel CRC and rootfs identical to separately archived 2022 original; may populate either physical bank only after reviewed restore planning'},
        'stock2026_package': {'path': str(stock26_path), **metadata(tar_data), 'members': members,
            'kernel_uimage': kernel26, 'rootfs': root26,
            'package_compatibility_token': package['check_version.txt'].decode('ascii').strip(),
            'firmware_version': package['fwu_ver'].decode('ascii').strip(),
            'padded_partition_sha256': {name: sha(data) for name, data in padded26.items()},
            'contains_boot_env_or_config': False,
            'assessment': 'complete update pair; package name V3.1re, rootfs v3.0 and compatibility token HG1V2 require revision reconciliation; MD5 is integrity evidence, not vendor authenticity'},
        'stock2021_evidence': {'root': str(args.firmware / 'FW tenda 2021'),
            'available': 'extracted userspace tree', 'complete_kernel_rootfs_pair_found': False,
            'version': {name: read(args.firmware / 'FW tenda 2021' / name).decode('utf-8').strip() for name in VERSION_FILES}},
        'historical_config_exports': exports,
        'preservation': {'preserve_current_config_mtd3': True,
            'preserve_identity_and_calibration': True,
            'historical_backups_replace_fresh_reads': False,
            'config_exports_are_raw_flash_backups': False,
            'historical_environments_are_pristine_stock': False,
            'note': 'historical env selects bank B and already contains zrv variables; mtd3 was captured after ZRV1 configuration migration. Preserve fresh full config and both env before considering only explicit boot-policy changes.'},
        'existing_routes': {
            'zrvboot_install_tool': 'forward-only pinned stock-to-ZRVBoot migration; not an uninstall tool',
            'zrvboot_recovery': 'signed kernel/rootfs banks only; cannot restore mtd0',
            'legacy_mode': 'keeps mtd0 read-only and arms full config factory reset; unsuitable for preservation-first stock restoration',
            'vendor_preloader_xmodem': 'documented destructive defect; not a qualified recovery route',
            'spi_restore_builder': 'offline assembly of exact 8 MiB image from mtdN.bin inputs; no current restore image generated',
            'external_spi_boot_restore': 'documented fallback selecting only boot region; requires actual flash identification, repeated identical fresh reads, power isolation and verified readback',
        },
        'requirements_before_boot_rewrite': [
            'Confirm actual board/flash identity and current running bootloader against approved historical references.',
            'Capture fresh complete raw mtd0..mtd7 and redundant env/config copies; verify repeat reads and preserve private copies outside the source tree.',
            'Check current config provenance and all optical/identity files separately; never replace them with generic stock defaults or another unit data.',
            'Choose and validate a complete stock kernel/rootfs pair for the exact revision; prepare both bank partition images and their hashes before altering boot policy.',
            'Review current environment bootargs, selection, redundant flags/CRC, reset flags and ZRV variables; preserve unrelated per-unit settings and avoid blind historical-env restoration.',
            'Have a qualified route to write and recover the single-copy boot region; existing software installers do not provide stock uninstall.',
            'Confirm full readback equality for modified regions and preserved env/config before first reboot; then validate stock version and retained identity without optical activation.',
        ],
        'checks': checks,
        'private_data_policy': 'No unit credential, serial, MAC, raw configuration or optical calibration value exported; source files unchanged.',
    }


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--firmware', type=Path, default=Path('/home/anyelo/Firmware Work'))
    p.add_argument('--zrvboot', type=Path, default=Path('/home/anyelo/zrvboot-repo'))
    p.add_argument('--migration', type=Path, default=Path('/home/anyelo/ont-migrate-20260830-c83a353f2388'))
    p.add_argument('--unsquashfs', type=Path, default=REPO / 'staging_dir/host/bin/unsquashfs4')
    p.add_argument('--report', type=Path, default=Path(__file__).parent / 'reports/stock-restoration-audit.json')
    args = p.parse_args()
    result = audit(args)
    args.report.parent.mkdir(parents=True, exist_ok=True)
    args.report.write_text(json.dumps(result, indent=2, sort_keys=True) + '\n')
    print(json.dumps({'offline_audit_pass': result['offline_audit_pass'],
                      'checks': len(result['checks']), 'ready_to_rewrite_boot': False,
                      'report': str(args.report)}, indent=2))
    return 0 if result['offline_audit_pass'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
