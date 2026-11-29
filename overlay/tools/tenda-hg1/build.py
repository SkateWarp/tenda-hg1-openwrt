#!/usr/bin/env python3
"""Build and verify the HG1 port offline; never sign, flash or contact a device."""
import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

from check_image import inspect
from flash_layout import LAYOUT

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / 'artifacts/hg1'
MANIFEST = 'build-manifest.json'
CORE_ARTIFACTS = {
    'kernel': 'unsigned-kernel.bin', 'rootfs': 'unsigned-rootfs.bin',
    'dtb': 'board.dtb', 'kernel_config': 'kernel.config',
    'openwrt_config': 'openwrt.config', 'httpd': 'ont-httpd',
    'preinit': '79_hg1_overlay',
    'rtk_factory': 'rtk_factory',
    'sysupgrade': 'hg1-sysupgrade.bin', 'factory': 'hg1-stock-migration.bin',
}


def now():
    return datetime.datetime.now(datetime.timezone.utc).isoformat()


def write_json(path, value):
    temporary = path.with_name(path.name + '.tmp')
    temporary.write_text(json.dumps(value, indent=2, sort_keys=True) + '\n')
    temporary.replace(path)


def file_record(path, anchor):
    if path.is_symlink():
        target = os.readlink(path)
        if anchor.resolve() not in path.resolve().parents:
            raise ValueError('Source link leaves the audit tree: ' + str(path))
        data = target.encode('utf-8')
        return {'path': path.relative_to(anchor).as_posix(), 'bytes': len(data),
                'sha256': hashlib.sha256(data).hexdigest(), 'link_target': target}
    if not path.is_file() or path.stat().st_size > 64 * 1024 * 1024:
        raise ValueError('Missing or oversized audit input: ' + str(path))
    data = path.read_bytes()
    return {'path': path.relative_to(anchor).as_posix(), 'bytes': len(data),
            'sha256': hashlib.sha256(data).hexdigest()}


def source_records():
    names = [
        'configs/tenda-hg1.config', 'configs/tenda-hg1-kernel.config',
        'config/Config-kernel.in', 'target/linux/generic/kernel-6.18',
        'package/kernel/linux/modules/hg1-network.mk',
        'package/network/utils/iproute2/patches/990-hg1-pedit-vlan-tci.patch',
        'package/kernel/linux/modules/netfilter.mk',
        'package/network/config/firewall4/Makefile',
        'package/network/config/firewall4/patches/010-allow-explicit-only-helpers.patch',
        'package/utils/tenda-hg1-port-policy/Makefile',
        'package/base-files/files/etc/init.d/boot',
        'package/utils/tenda-hg1-port-policy/files/10-hg1-validation',
        'package/utils/gpon-provision/files/gpon_provision.init',
        'target/linux/realtek-luna/image/taroko.mk',
        'target/linux/realtek-luna/Makefile',
        'target/linux/generic/hack-6.18/660-fq_codel_defaults.patch',
        'target/linux/realtek-luna/base-files/lib/upgrade/platform.sh',
        'target/linux/realtek-luna/files-6.18/arch/mips/boot/dts/realtek-luna/rtl9602c.dtsi',
        'target/linux/realtek-luna/base-files/etc/uci-defaults/09-luna-lan-addr',
        'target/linux/realtek-luna/base-files/lib/preinit/79_hg1_overlay',
        'target/linux/realtek-luna/files-6.18/arch/mips/boot/dts/realtek-luna/rtl9602c_tenda-hg1.dts',
        'target/linux/realtek-luna/files-6.18/arch/mips/realtek-luna/prom.c',
        'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek/Kconfig',
        'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek/Makefile',
        'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek/luna_gpon.c',
        'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek/tenda_hg1_gpon_profile.h',
        'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek/rtl9602c_eth.c',
        'target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek/rtl9602c_l34.c',
        'target/linux/gpon-common/files-6.18/drivers/net/gpon/Makefile',
        'tools/tenda-hg1/build.py', 'tools/tenda-hg1/check_image.py', 'tools/tenda-hg1/flash_layout.py',
        'tools/tenda-hg1/luci_feed.py', 'tools/tenda-hg1/luci-feed.lock.json',
        'tools/tenda-hg1/package_image.py', 'tools/tenda-hg1/sync_optics.py',
        'tools/tenda-hg1/check_package.py', 'tools/tenda-hg1/STOCK-UBOOT-INSTALL.template.txt',
        'target/linux/realtek-luna/base-files/lib/upgrade/hg1.sh',
        'target/linux/realtek-luna/base-files/lib/upgrade/hg1-config.sh',
        'tools/tenda-hg1/inspect_rootfs.py', 'tools/tenda-hg1/check_board_kernel.py',
        'tools/tenda-hg1/package_feed.py',
    ]
    package = ROOT / 'package/network/services/ont-mongoose'
    names.append((package / 'Makefile').relative_to(ROOT).as_posix())
    for subdir in ('src', 'files', 'www'):
        names.extend(p.relative_to(ROOT).as_posix() for p in (package / subdir).rglob('*') if p.is_file())
    provision = ROOT / 'package/utils/gpon-provision'
    names.append((provision / 'Makefile').relative_to(ROOT).as_posix())
    for subdir in ('src', 'files'):
        names.extend(p.relative_to(ROOT).as_posix() for p in (provision / subdir).rglob('*') if p.is_file())
    for directory in ('package/libs/mbedtls',
                      'package/kernel/linux/files',
                      'package/network/services/uhttpd',
                      'package/system/rpcd',
                      'package/utils/luci-app-hg1',
                      'package/utils/omci-mib',
                      'package/utils/tenda-hg1-factory-reset',
                      'package/utils/tenda-hg1-gateway-services',
                      'package/utils/tenda-hg1-sip-proxy',
                      'package/utils/tenda-hg1-port-policy/files',
                      'target/linux/realtek-luna/files-6.18',
                      'target/linux/realtek-luna/patches-6.18',
                      'target/linux/gpon-common/files-6.18',
                      'target/linux/gpon-common/patches-6.18',
                      'target/linux/generic/files-6.18',
                      'target/linux/generic/backport-6.18',
                      'target/linux/generic/pending-6.18',
                      'target/linux/generic/hack-6.18'):
        names.extend(p.relative_to(ROOT).as_posix() for p in (ROOT / directory).rglob('*') if p.is_file())
    from luci_feed import source_paths
    names.extend(source_paths())
    return [file_record(ROOT / name, ROOT) for name in sorted(set(names))]


def matching_records(records, anchor):
    errors = []
    for record in records:
        try:
            relative = Path(record['path'])
            if relative.is_absolute() or '..' in relative.parts:
                raise ValueError('invalid_record_path')
            path = anchor / relative
            if anchor.resolve() not in path.resolve().parents:
                raise ValueError('record_outside_anchor')
            if file_record(path, anchor) != record:
                errors.append(record['path'])
        except (OSError, ValueError, KeyError, TypeError):
            errors.append(record.get('path', '<invalid>'))
    return errors


def run(argv, name):
    env = dict(os.environ, PATH='/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin')
    print('Running ' + ' '.join(argv) + ' (log: ' + str(OUT / name) + ')', flush=True)
    with (OUT / name).open('w') as log:
        return subprocess.call(argv, cwd=ROOT, env=env, stdout=log, stderr=subprocess.STDOUT)


def configure():
    from sync_optics import sync
    sync(check=True)
    from luci_feed import prepare
    prepare()
    (ROOT / 'env').mkdir(exist_ok=True)
    for source, target in (('configs/tenda-hg1.config', '.config'), ('configs/tenda-hg1-kernel.config', 'env/kernel-config')):
        src, dst = ROOT / source, ROOT / target
        if not dst.exists() or src.read_bytes() != dst.read_bytes():
            shutil.copyfile(src, dst)
    code = run(['make', 'defconfig'], 'defconfig.log')
    if code:
        return code
    config = (ROOT / '.config').read_text().splitlines()
    devices = [line for line in config
               if line.startswith('CONFIG_TARGET_DEVICE_realtek_luna_taroko_DEVICE_') and line.endswith('=y')]
    if devices != ['CONFIG_TARGET_DEVICE_realtek_luna_taroko_DEVICE_tenda_hg1=y']:
        raise RuntimeError('This configuration must select only the HG1 device')
    for required in ('CONFIG_PACKAGE_ont-mongoose=m', 'CONFIG_PACKAGE_kmod-hg1-network=y',
                     'CONFIG_PACKAGE_luci-light=y', 'CONFIG_PACKAGE_luci-app-hg1=m',
                     'CONFIG_PACKAGE_luci-ledtrig-switch-panel=y', 'CONFIG_PACKAGE_luci-proto-pppoe-half=y',
                     'CONFIG_PACKAGE_kmod-hg1-gpon=m', 'CONFIG_PACKAGE_gpon-provision=m',
                     'CONFIG_PACKAGE_gpon-factory-data=y', 'CONFIG_PACKAGE_omci-mib=m',
                     'CONFIG_PACKAGE_uhttpd-mod-ubus=y', 'CONFIG_PACKAGE_rpcd=y',
                     'CONFIG_KERNEL_IPV6=m', 'CONFIG_KERNEL_IP_MROUTE=y',
                     'CONFIG_KERNEL_IPV6_MROUTE=y', 'CONFIG_PACKAGE_tenda-hg1-gateway-services=m',
                     'CONFIG_PACKAGE_tenda-hg1-iptv=m',
                     'CONFIG_PACKAGE_tenda-hg1-sip-proxy=m', 'CONFIG_PACKAGE_tenda-hg1-sip-binary=y',
                     'CONFIG_BUSYBOX_CONFIG_UNXZ=y',
                     'CONFIG_PACKAGE_kmod-hg1-sip-nat=m'):
        if required not in config:
            raise RuntimeError('Expanded configuration is missing ' + required)
    for excluded in ('CONFIG_PACKAGE_onu-cwmp',):
        if any(line.startswith(excluded + '=') for line in config):
            raise RuntimeError('Expanded HG1 configuration unexpectedly enables ' + excluded)
    return 0


def unique(paths, description):
    paths = [p for p in paths if p.is_file()]
    if len(paths) != 1:
        raise ValueError('Expected one ' + description + '; found ' + str(len(paths)))
    return paths[0]


def collect():
    audits = list((ROOT / 'build_dir').glob('target-*/linux-realtek-luna_taroko/hg1-audit'))
    if len(audits) != 1:
        raise ValueError('No unique HG1 payload audit directory')
    audit = audits[0]
    rootfs = audit / 'unsigned-rootfs.bin'
    if not rootfs.is_file():
        # Keep oversized builds measurable even when OpenWrt skips image recipes.
        rootfs = unique(audit.parent.glob('root.squashfs*'), 'fallback SquashFS')
    sources = {
        'kernel': audit / 'unsigned-kernel.bin', 'rootfs': rootfs,
        'sysupgrade': unique((ROOT / 'bin/targets/realtek-luna/taroko').glob('*tenda_hg1*sysupgrade.bin'), 'HG1 sysupgrade package'),
        'dtb': audit.parent / 'image-rtl9602c_tenda-hg1.dtb',
        'kernel_config': unique(audit.parent.glob('linux-*/.config'), 'effective kernel configuration'),
        'openwrt_config': ROOT / '.config',
        'httpd': unique((ROOT / 'build_dir').glob('target-*/ont-mongoose-*/ipkg-*/ont-mongoose/usr/sbin/ont-httpd'),
                        'packaged Mongoose executable'),
        'preinit': ROOT / 'target/linux/realtek-luna/base-files/lib/preinit/79_hg1_overlay',
        'rtk_factory': unique((ROOT / 'build_dir').glob('target-*/gpon-provision-*/ipkg-*/gpon-factory-data/usr/sbin/rtk_factory'),
                              'packaged factory/optical adapter'),
    }
    origins = {}
    for key, source in sources.items():
        file_record(source, ROOT)
        shutil.copyfile(source, OUT / CORE_ARTIFACTS[key])
        origins[key] = source.relative_to(ROOT).as_posix()
    from package_image import factory_image
    factory_image(sources['kernel'], sources['rootfs'], OUT / CORE_ARTIFACTS['factory'])
    origins['factory'] = 'generated from audited kernel/rootfs; flash offset 0x76000'
    return origins


def validator(script, arguments, filename, field, minimum_checks):
    path = OUT / filename
    path.unlink(missing_ok=True)
    try:
        with path.open('w') as output, (OUT / (filename + '.stderr.log')).open('w') as error:
            code = subprocess.call([sys.executable, str(ROOT / 'tools/tenda-hg1' / script)] + arguments,
                                   cwd=ROOT, stdout=output, stderr=error)
        report = json.loads(path.read_text())
        checks = report.get('checks', [])
        return code == 0 and report.get(field) is True and len(checks) >= minimum_checks
    except (OSError, ValueError, TypeError):
        return False


def validate_artifacts(prefix=''):
    paths = {key: OUT / name for key, name in CORE_ARTIFACTS.items()}
    bank = inspect(paths['kernel'], paths['rootfs'], paths['dtb'])
    write_json(OUT / (prefix + 'bank-fit.json'), bank)
    rootfs_ok = validator('inspect_rootfs.py', [str(paths['rootfs']), '--ethernet-base',
                          '--expected-rtk', str(paths['rtk_factory'])],
                          prefix + 'rootfs-inspection.json', 'passed', 17)
    board_ok = validator('check_board_kernel.py', ['--dtb', str(paths['dtb']), '--kernel-config',
                         str(paths['kernel_config']), '--preinit', str(paths['preinit']), '--optical-module'],
                         prefix + 'board-kernel-check.json', 'pass', 20)
    from check_package import inspect as inspect_package, write_stock_instructions
    package = inspect_package()
    if package['status'] == 'PASS':
        package['installation_instructions'] = write_stock_instructions(package)
    else:
        (OUT / 'STOCK-UBOOT-INSTALL.txt').unlink(missing_ok=True)
    write_json(OUT / (prefix + 'package-check.json'), package)
    return {'bank_structure_and_fit': bank['status'] == 'PASS',
            'upgrade_package_and_installation_instructions': package['status'] == 'PASS',
            'rootfs_contents_and_expected_httpd': rootfs_ok,
            'board_and_effective_kernel_config': board_ok}


def staged_sources():
    """Verify actual kernel/package staging copies, not just source timestamps."""
    kernel = unique((ROOT / 'build_dir').glob(
        'target-*/linux-realtek-luna_taroko/linux-*/drivers/net/ethernet/realtek/luna_gpon.c'),
        'staged Luna GPON source').parents[4]
    pairs = []
    for family in ('realtek-luna', 'gpon-common', 'generic'):
        overlay = ROOT / 'target/linux' / family / 'files-6.18'
        for p in overlay.rglob('*'):
            if p.is_file() and p.suffix in ('.c', '.h', '.inc'):
                pairs.append((p, kernel / p.relative_to(overlay)))
    for package_path, marker in (('utils/gpon-provision', 'rtk_factory.c'),
                                 ('utils/omci-mib', 'omci-mib.c'),
                                 ('network/services/ont-mongoose', 'mongoose.c')):
        package = ROOT / 'package' / package_path
        name = package.name
        staged = unique((ROOT / 'build_dir').glob('target-*/' + name + '-*/' + marker),
                        'staged ' + name + ' source').parent
        pairs.extend((p, staged / p.name) for p in (package / 'src').iterdir() if p.is_file())
        if name == 'omci-mib':
            abi = ROOT / 'target/linux/gpon-common/files-6.18/drivers/net/gpon/gpon_omci_mib_abi.h'
            pairs.append((abi, staged / abi.name))
    mismatches = []
    for p, staged in pairs:
        expected = p.read_bytes()
        if p.relative_to(ROOT).as_posix() == 'target/linux/realtek-luna/files-6.18/net/sched/sch_fq_codel.c':
            # OpenWrt applies this generic small-memory patch after copying
            # overlays. Reproduce the exact transformation; do not skip it.
            patch = ROOT / 'target/linux/generic/hack-6.18/660-fq_codel_defaults.patch'
            expected = subprocess.check_output(['patch', '--silent', '--batch', '--fuzz=0',
                                                 '-o', '-', str(p), str(patch)])
        if p.relative_to(ROOT).as_posix() == 'target/linux/generic/files-6.18/kernel/module/main.c':
            patch = (ROOT / 'target/linux/generic/hack-6.18/204-module_strip.patch').read_text()
            part = patch.split('--- a/kernel/module/main.c\n', 1)[1].split('\n--- a/', 1)[0]
            part = '--- a/kernel/module/main.c\n' + part + '\n'
            expected = subprocess.check_output(['patch', '--silent', '--batch', '--fuzz=0',
                                               '-o', '-', str(p)], input=part.encode())
        if p.relative_to(ROOT).as_posix() == 'target/linux/realtek-luna/files-6.18/arch/mips/kernel/traps.c':
            patch = (ROOT / 'target/linux/realtek-luna/patches-6.18/200-realtek-luna-rlx-hybrid-core.patch').read_text()
            header = '--- linux-6.18.31.orig/arch/mips/kernel/traps.c\n'
            part = header + patch.split(header, 1)[1].split('\nIndex: ', 1)[0] + '\n'
            expected = subprocess.check_output(['patch', '--silent', '--batch', '--fuzz=0',
                                               '-o', '-', str(p)], input=part.encode())
        if not staged.is_file() or expected != staged.read_bytes():
            mismatches.append(p.relative_to(ROOT).as_posix())
    return {'pass': bool(pairs) and not mismatches, 'checked_files': len(pairs),
            'mismatched_or_missing': mismatches}


def check_existing():
    try:
        manifest = json.loads((OUT / MANIFEST).read_text())
        if (manifest.get('schema_version') != 1 or manifest.get('status') != 'PASS'
                or manifest.get('build_exit_code') != 0 or manifest.get('build_complete') is not True):
            raise ValueError('No prior complete successful build manifest')
        artifacts = manifest['artifacts']
        if not set(CORE_ARTIFACTS).issubset(artifacts):
            raise ValueError('Incomplete build artifact manifest')
        for key, name in CORE_ARTIFACTS.items():
            if artifacts[key]['path'] != name:
                raise ValueError('Unexpected core artifact path')
        changed = matching_records(artifacts.values(), OUT)
        changed += matching_records(manifest['sources'], ROOT)
        if changed:
            raise ValueError('Manifest mismatch: ' + ', '.join(changed))
        # Sources may have been added/removed since the build as well as edited.
        if source_records() != manifest['sources']:
            raise ValueError('Relevant source inventory differs from the completed build')
        checks = validate_artifacts('recheck-')
        report = {'status': 'PASS' if all(checks.values()) else 'FAIL',
                  'verified_build_id': manifest['build_id'], 'checked_at_utc': now(), 'checks': checks}
    except (OSError, ValueError, KeyError, TypeError) as error:
        report = {'status': 'FAIL', 'error': str(error), 'checked_at_utc': now()}
    write_json(OUT / 'recheck-summary.json', report)
    print(json.dumps(report, indent=2))
    return 0 if report['status'] == 'PASS' else 1


def build(jobs):
    manifest = {'schema_version': 1, 'status': 'IN_PROGRESS', 'build_complete': False,
                'build_exit_code': None, 'build_id': now(), 'started_at_utc': now(),
                'scope': 'Offline completed build, payload identity, structure, bank fit, rootfs and board checks; no hardware qualification',
                'hardware_boot_tested': False, 'flash_written': False,
                'firmware_layout': LAYOUT, 'production_ready': False,
                'optical_activation_implemented': True, 'optical_activation_hardware_tested': False,
                'configuration_persistence_configured': True, 'persistence_hardware_tested': False}
    write_json(OUT / MANIFEST, manifest)  # Invalidate an older PASS before configure can fail.
    try:
        code = configure()
        if code:
            raise RuntimeError('Configuration failed with exit ' + str(code))
        manifest['sources'] = source_records()
        manifest['upstream_commit'] = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip()
        for pattern in ('target-*/linux-realtek-luna_taroko/hg1-audit/unsigned-*.bin',
                        'target-*/linux-realtek-luna_taroko/root.squashfs*'):
            for path in (ROOT / 'build_dir').glob(pattern):
                if path.is_file():
                    path.unlink()
        for name in (*CORE_ARTIFACTS.values(), 'bank-fit.json', 'rootfs-inspection.json', 'board-kernel-check.json'):
            (OUT / name).unlink(missing_ok=True)
        code = run(['make', '-j' + str(jobs), 'V=s'], 'build.log')
        manifest['build_exit_code'] = code
        manifest['build_complete'] = code == 0
        manifest['payload_origins'] = collect()
        checks = validate_artifacts()
        staged = staged_sources()
        write_json(OUT / 'staged-sources.json', staged)
        checks['compiled_staging_matches_sources'] = staged['pass']
        checks['make_completed_successfully'] = code == 0
        checks['sources_unchanged_during_build'] = source_records() == manifest['sources']
        manifest['checks'] = checks
        manifest['artifacts'] = {key: file_record(OUT / name, OUT) for key, name in CORE_ARTIFACTS.items()}
        for key, name in (('bank_report', 'bank-fit.json'), ('rootfs_report', 'rootfs-inspection.json'),
                          ('board_report', 'board-kernel-check.json'), ('staging_report', 'staged-sources.json'),
                          ('package_report', 'package-check.json'), ('installation_instructions', 'STOCK-UBOOT-INSTALL.txt')):
            manifest['artifacts'][key] = file_record(OUT / name, OUT)
        manifest['status'] = 'PASS' if all(checks.values()) else 'FAIL'
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        manifest['status'] = 'FAIL'
        manifest['error'] = str(error)
    manifest['finished_at_utc'] = now()
    write_json(OUT / MANIFEST, manifest)
    print(json.dumps(manifest, indent=2))
    return 0 if manifest['status'] == 'PASS' else 1


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('action', choices=('configure', 'build', 'check'), nargs='?', default='build')
    ap.add_argument('--jobs', type=int, default=12)
    args = ap.parse_args()
    if args.jobs < 1:
        ap.error('--jobs must be positive')
    OUT.mkdir(parents=True, exist_ok=True)
    if args.action == 'check':
        return check_existing()
    if args.action == 'configure':
        return configure()
    return build(args.jobs)


if __name__ == '__main__':
    raise SystemExit(main())
