#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Inspect an offline HG1 SquashFS with host unsquashfs; execute no target file.

Extraction is confined to a private temporary directory. Reports contain
metadata and policy results, never credential contents or password hashes.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
POLICY = ROOT / 'package/utils/tenda-hg1-port-policy/Makefile'
WWW = ROOT / 'package/network/services/ont-mongoose/www'
PLATFORM_FILES = ROOT / 'target/linux/realtek-luna/base-files'
UPGRADE_HANDOFF = ('lib/upgrade/hg1.sh', 'lib/upgrade/hg1-config.sh',
                   'lib/upgrade/platform.sh', 'lib/preinit/79_hg1_overlay')
REMOVED = (
    'etc/dropbear/authorized_keys', 'etc/init.d/telnet',
    'etc/init.d/gpon-wan-recover', 'etc/init.d/onu_crashlog',
    'etc/init.d/onu-bank-commit', 'usr/sbin/onu-bank-commit',
    'etc/init.d/gpio_switch',
    'etc/init.d/gpon_wan_auto', 'etc/init.d/gpon_vlan_watch', 'etc/init.d/gpon_capture',
    'usr/sbin/gpon-wan-discover',
    'usr/sbin/gpon-wan-recover', 'etc/uci-defaults/99-onu-telnet',
    'etc/uci-defaults/99-onu-serial-autologin',
    'etc/uci-defaults/99-onu-wan-recover', 'etc/uci-defaults/99-onu-wifi',
    'etc/uci-defaults/99-onu-http-only', 'etc/uci-defaults/99-onu-dns-queryport',
    'etc/uci-defaults/25_flow_offload', 'etc/config/wireless',
    'lib/firmware/rtlwifi/rtl8192fefw.bin',
    'usr/libexec/rpcd/gpon',
)
FORBIDDEN_SERVICES = ('telnet', 'gpon-wan-recover', 'onu_crashlog', 'onu-bank-commit',
                      'gpio_switch', 'gpon_wan_auto', 'gpon_vlan_watch', 'gpon_capture')
SECRET_KEYS = {
    'password', 'passwd', 'pass', 'psk', 'secret', 'token', 'private_key',
    'mqtt_pass', 'ploam_passwd', 'loid_passwd', 'key',
}
PRIVATE_PEM = re.compile(
    rb'(?m)^-----BEGIN (?:[A-Z0-9]+ )?PRIVATE KEY-----\r?\n'
    rb'[\s\S]{16,200000}?^-----END (?:[A-Z0-9]+ )?PRIVATE KEY-----'
)


class InspectionError(Exception):
    """A fixed, non-secret error code suitable for the report."""


def bounded_regular(path, limit=64 * 1024 * 1024):
    with Path(path).open('rb') as stream:
        info = os.fstat(stream.fileno())
        if not stat.S_ISREG(info.st_mode) or info.st_size > limit:
            raise InspectionError('input_not_bounded_regular_file')
        data = stream.read(limit + 1)
    if len(data) != info.st_size:
        raise InspectionError('input_changed_during_read')
    return data


def target_path(root, name):
    """Resolve rootfs symlinks within rootfs, never through the host /lib etc."""
    pending = list(PurePosixPath(name).parts)
    resolved = []
    hops = 0
    while pending:
        component = pending.pop(0)
        if component in ('/', '.', ''):
            continue
        if component == '..':
            if resolved:
                resolved.pop()
            continue
        candidate = root.joinpath(*resolved, component)
        info = candidate.lstat()
        if stat.S_ISLNK(info.st_mode):
            hops += 1
            if hops > 40:
                raise InspectionError('rootfs_symlink_loop')
            link = PurePosixPath(os.readlink(candidate))
            if link.is_absolute():
                resolved = []
            pending = list(link.parts) + pending
        else:
            resolved.append(component)
    return root.joinpath(*resolved)


def root_read(root, name, limit=16 * 1024 * 1024):
    return bounded_regular(target_path(root, name), limit)


def upgrade_handoff_matches(root, files):
    return all(name in files and root_read(root, name) == (PLATFORM_FILES / name).read_bytes()
               for name in UPGRADE_HANDOFF)


def elf_metadata(data):
    if len(data) < 52 or data[:7] != b'\x7fELF\x01\x02\x01':
        raise InspectionError('ont_httpd_not_elf32_big_endian')
    h = struct.unpack_from('>HHIIIIIHHHHHH', data, 16)
    kind, machine, phoff, flags = h[0], h[1], h[4], h[6]
    if kind not in (2, 3) or machine != 8 or h[7] != 52 or h[8] != 32:
        raise InspectionError('ont_httpd_not_mips_executable')
    count = h[9]
    if not 0 < count <= 64 or phoff > len(data) or count * 32 > len(data) - phoff:
        raise InspectionError('elf_program_headers_out_of_bounds')
    segments = [struct.unpack_from('>8I', data, phoff + 32 * i) for i in range(count)]
    def span(off, size):
        if off > len(data) or size > len(data) - off:
            raise InspectionError('elf_segment_out_of_bounds')
        return data[off:off + size]
    interpreter = None
    dynamic = None
    for seg in segments:
        if seg[0] == 3:
            raw = span(seg[1], seg[4])
            if not raw.endswith(b'\0') or len(raw) > 256:
                raise InspectionError('elf_interpreter_invalid')
            interpreter = raw[:-1].decode('ascii')
        elif seg[0] == 2:
            dynamic = span(seg[1], seg[4])
    if dynamic is None or len(dynamic) % 8:
        raise InspectionError('elf_dynamic_table_missing_or_invalid')
    needed_offsets, string_addr, string_size = [], None, None
    for tag, value in struct.iter_unpack('>II', dynamic):
        if tag == 0:
            break
        if tag == 1:
            needed_offsets.append(value)
        elif tag == 5:
            string_addr = value
        elif tag == 10:
            string_size = value
    if string_addr is None or string_size is None or string_size > 1024 * 1024:
        raise InspectionError('elf_dynamic_strings_missing_or_invalid')
    candidates = [seg[1] + string_addr - seg[2] for seg in segments
                  if seg[0] == 1 and string_addr >= seg[2]
                  and string_addr - seg[2] <= seg[4]
                  and string_size <= seg[4] - (string_addr - seg[2])]
    if len(candidates) != 1:
        raise InspectionError('elf_dynamic_strings_not_file_backed')
    strings = span(candidates[0], string_size)
    needed = []
    for off in needed_offsets:
        if off >= len(strings):
            raise InspectionError('elf_needed_name_out_of_bounds')
        end = strings.find(b'\0', off)
        if end < 0 or end - off > 256:
            raise InspectionError('elf_needed_name_invalid')
        name = strings[off:end].decode('ascii')
        if not re.fullmatch(r'[A-Za-z0-9_.+-]+', name):
            raise InspectionError('elf_needed_name_invalid')
        needed.append(name)
    return {'class': 'ELF32', 'endian': 'big', 'machine': 'MIPS',
            'elf_type': kind, 'flags': flags, 'interpreter': interpreter,
            'needed': needed, 'bytes': len(data)}


def module_metadata(data):
    """Read ET_REL and .modinfo; never invoke target modinfo or load a module."""
    if len(data) < 52 or data[:7] != b'\x7fELF\x01\x02\x01':
        raise InspectionError('module_not_elf32_big_endian')
    h = struct.unpack_from('>HHIIIIIHHHHHH', data, 16)
    if h[0] != 1 or h[1] != 8 or h[7] != 52 or h[10] != 40:
        raise InspectionError('module_not_mips_et_rel')
    off, count, names_index = h[5], h[11], h[12]
    if not count or names_index >= count or off > len(data) or count * 40 > len(data) - off:
        raise InspectionError('module_section_headers_invalid')
    headers = [struct.unpack_from('>10I', data, off + 40 * i) for i in range(count)]
    def content(header):
        start, size = header[4:6]
        if start > len(data) or size > len(data) - start:
            raise InspectionError('module_section_out_of_bounds')
        return data[start:start + size]
    names = content(headers[names_index])
    info = None
    for header in headers:
        if header[0] >= len(names):
            raise InspectionError('module_section_name_invalid')
        name = names[header[0]:].split(b'\0', 1)[0]
        if name == b'.modinfo':
            if info is not None:
                raise InspectionError('module_duplicate_modinfo')
            info = content(header)
    if info is None or len(info) > 1024 * 1024:
        raise InspectionError('module_modinfo_missing_or_invalid')
    fields = {}
    for item in info.split(b'\0'):
        key, sep, value = item.partition(b'=')
        if sep and key in (b'name', b'depends', b'vermagic'):
            if key in fields:
                raise InspectionError('module_duplicate_metadata_field')
            fields[key] = value.decode('ascii')
    if set(fields) != {b'name', b'depends', b'vermagic'}:
        raise InspectionError('module_required_metadata_missing')
    name = fields[b'name']
    dependencies = fields[b'depends'].split(',') if fields[b'depends'] else []
    if any(not re.fullmatch(r'[A-Za-z0-9_-]+', value) for value in [name] + dependencies):
        raise InspectionError('module_name_or_dependencies_invalid')
    vermagic = fields[b'vermagic']
    if not vermagic or len(vermagic) > 256 or not re.fullmatch(r'[A-Za-z0-9_.+ -]+', vermagic):
        raise InspectionError('module_vermagic_invalid')
    return {'class': 'ELF32', 'endian': 'big', 'machine': 'MIPS',
            'elf_type': 'ET_REL', 'name': name, 'depends': dependencies,
            'vermagic': vermagic, 'bytes': len(data)}


def network_module_facts(root, files):
    candidates = {}
    for path in files:
        if path.startswith('lib/modules/') and path.endswith('.ko'):
            name = PurePosixPath(path).name[:-3].replace('-', '_')
            candidates.setdefault(name, []).append(path)
    required = ('ipv6', 'bridge', 'af_packet', 'nft_meta_bridge')
    # Audit all installed modules, not only the new network package. Moving
    # IPv6 out of vmlinux also changes dependencies of netfilter modules.
    pending = sorted(set(required) | set(candidates))
    visited, modules, errors = set(), [], []
    while pending:
        name = pending.pop(0).replace('-', '_')
        if name in visited:
            continue
        visited.add(name)
        if len(visited) > 128:
            errors.append({'module': name, 'error': 'dependency_closure_too_large'})
            break
        paths = candidates.get(name, [])
        if len(paths) != 1:
            errors.append({'module': name, 'error': 'missing_or_ambiguous_module', 'matches': len(paths)})
            continue
        path = paths[0]
        try:
            module = module_metadata(root_read(root, path))
            if module['name'].replace('-', '_') != name:
                raise InspectionError('module_filename_name_mismatch')
            version = PurePosixPath(path).parts[2]
            if module['vermagic'].split()[0] != version:
                raise InspectionError('module_vermagic_directory_mismatch')
            modules.append(dict(module, path=path, kernel_directory=version))
            pending.extend(module['depends'])
        except InspectionError as error:
            errors.append({'module': name, 'error': str(error)})
        except (OSError, ValueError, UnicodeError, struct.error):
            errors.append({'module': name, 'error': 'module_read_or_decode_failed'})
    versions = {m['vermagic'] for m in modules}
    if len(versions) > 1:
        errors.append({'error': 'dependency_vermagic_mismatch'})
    by_name = {m['name'].replace('-', '_'): m for m in modules}
    network_closure, pending = set(), list(required)
    while pending:
        name = pending.pop(0).replace('-', '_')
        if name in network_closure:
            continue
        network_closure.add(name)
        if name in by_name:
            pending.extend(by_name[name]['depends'])
    return {'audit_scope': 'all_installed_modules',
            'required_modules': list(required), 'inspected_modules': modules,
            'installed_module_file_count': sum(len(paths) for paths in candidates.values()),
            'network_dependency_names': sorted(network_closure),
            'errors': errors, 'all_required_and_dependencies_resolved': not errors}


def network_boot_facts(root, files, modules):
    paths = ('etc/modules.d/08-hg1-network', 'etc/modules-boot.d/08-hg1-network',
             'etc/init.d/network', 'etc/rc.d/S20network', 'sbin/kmodloader',
             'sbin/init', 'sbin/netifd')
    facts = {'missing_files': [p for p in paths if p not in files]}
    if facts['missing_files']:
        facts['boot_load_before_netifd_configured'] = False
        return facts
    try:
        regular = root_read(root, paths[0]).decode('ascii')
        boot = root_read(root, paths[1]).decode('ascii')
        listed = [line.split()[0].replace('-', '_') for line in regular.splitlines()
                  if line.strip() and not line.lstrip().startswith('#')]
        facts['modules_listed'] = listed
        facts['required_modules_listed'] = all(m in listed for m in ('ipv6', 'bridge', 'af_packet'))
        inspected = {m['name'].replace('-', '_') for m in modules['inspected_modules']}
        facts['listed_modules_resolve'] = all(m in inspected for m in listed)
        facts['boot_entry_matches_regular'] = boot == regular
        facts['boot_link_resolves'] = target_path(root, paths[1]) == root / paths[0]
        init = root_read(root, 'sbin/init')
        facts['init_contains_boot_module_loader'] = (b'/sbin/kmodloader\0' in init
                                                     and b'/etc/modules-boot.d/\0' in init)
        facts['module_loader_is_mips'] = elf_metadata(root_read(root, 'sbin/kmodloader'))['machine'] == 'MIPS'
        service = root_read(root, paths[2]).decode('utf-8')
        facts['netifd_start_20'] = (bool(re.search(r'(?m)^START=20\s*$', service))
                                  and 'procd_set_param command /sbin/netifd' in service
                                  and target_path(root, paths[3]) == root / paths[2])
        facts['netifd_is_mips'] = elf_metadata(root_read(root, 'sbin/netifd'))['machine'] == 'MIPS'
        facts['boot_load_before_netifd_configured'] = all(facts[key] for key in (
            'required_modules_listed', 'listed_modules_resolve',
            'boot_entry_matches_regular', 'boot_link_resolves',
            'init_contains_boot_module_loader', 'module_loader_is_mips',
            'netifd_start_20', 'netifd_is_mips'))
    except (OSError, InspectionError, ValueError, UnicodeError):
        facts['boot_load_before_netifd_configured'] = False
        facts['error'] = 'boot_module_configuration_unreadable'
    return facts


def inventory(root):
    result = {}
    for directory, dirs, files in os.walk(root, followlinks=False):
        for name in dirs + files:
            path = Path(directory) / name
            result[path.relative_to(root).as_posix()] = path.lstat()
            if len(result) > 100000:
                raise InspectionError('rootfs_file_count_exceeded')
    return result


def list_special_entries(tool, image):
    """Exclude only listed device/FIFO/socket nodes, never ordinary files.

    The staged SquashFS tool has no -no-specials option. Reading its numeric
    long listing avoids a privileged mknod attempt and does not suppress
    extraction errors for any regular file, directory or symlink.
    """
    result = subprocess.run([str(tool), '-lln', '-no-xattrs', str(image)],
                            capture_output=True, timeout=60,
                            env=dict(os.environ, LC_ALL='C'))
    if result.returncode:
        raise InspectionError('host_unsquashfs_listing_failed')
    pattern = re.compile(r'^([cbps])[rwxSsTt-]{9}\s+\d+/\d+\s+'
                         r'(?:\d+,\s*\d+|\d+)\s+\d{4}-\d{2}-\d{2}\s+'
                         r'\d{2}:\d{2}\s+squashfs-root/(.+)$')
    kinds = {'c': 'character_device', 'b': 'block_device', 'p': 'fifo', 's': 'socket'}
    special = []
    for line in result.stdout.decode('utf-8', 'strict').splitlines():
        if not re.match(r'^[cbps][rwxSsTt-]{9}\s', line):
            continue
        match = pattern.fullmatch(line)
        if not match:
            raise InspectionError('special_entry_listing_format_unsupported')
        name = match.group(2)
        if (not re.fullmatch(r'[A-Za-z0-9_./+-]+', name)
                or name.startswith('/') or '..' in PurePosixPath(name).parts):
            raise InspectionError('special_entry_name_unsupported')
        special.append({'path': name, 'kind': kinds[match.group(1)]})
    return special


def credential_facts(root, files):
    private_count = authorized_count = literal_count = hash_count = references = 0
    account_files = 0
    root_placeholder = False
    config_files = 0
    named_keys = re.compile(r'(^|/)(?:id_(?:rsa|dsa|ecdsa|ed25519)|'
                            r'ssh_host_[^/]+_key|dropbear_[^/]+_host_key|key\.pem)$')
    for name, info in files.items():
        basename = PurePosixPath(name).name
        if basename == 'authorized_keys' or basename.startswith('authorized_keys.'):
            authorized_count += 1
        if named_keys.search(name):
            if stat.S_ISREG(info.st_mode):
                private_count += 1
                continue
            if stat.S_ISLNK(info.st_mode):
                try:
                    private_count += bool(root_read(root, name))
                except FileNotFoundError:
                    pass  # a runtime-generated target is not embedded data
        if not stat.S_ISREG(info.st_mode):
            continue
        # All text PEM files, regardless of filename; ELF/files containing NUL
        # are not treated as private-key text because TLS libraries contain
        # parser marker literals. Binary host keys are caught by names above.
        raw = bounded_regular(root / name, 32 * 1024 * 1024)
        if b'\0' not in raw and PRIVATE_PEM.search(raw):
            private_count += 1
        if name in ('etc/passwd', 'etc/shadow'):
            account_files += 1
            for line in raw.decode('utf-8', 'replace').splitlines():
                if not line or line.startswith('#'):
                    continue
                fields = line.split(':')
                if len(fields) < 2:
                    raise InspectionError('account_database_invalid')
                password = fields[1]
                placeholder = password in ('', 'x') or bool(re.fullmatch(r'[!*]+', password))
                hash_count += not placeholder
                if name == 'etc/shadow' and fields[0] == 'root':
                    root_placeholder = placeholder
        if name.startswith(('etc/config/', 'etc/ont/')) and b'\0' not in raw:
            config_files += 1
            for line in raw.decode('utf-8', 'replace').splitlines():
                line = line.strip()
                if not line or line.startswith('#'):
                    continue
                match = re.match(r"option\s+['\"]?([A-Za-z0-9_]+)['\"]?\s+(.+)$", line)
                if not match:
                    match = re.match(r'([A-Za-z0-9_]+)\s*=\s*(.*)$', line)
                if match and match.group(1).lower() in SECRET_KEYS:
                    # Blank quoted or unquoted values are the only accepted
                    # shipping defaults for these literal credential fields.
                    value = match.group(2).strip()
                    if value not in ('', "''", '""'):
                        # Official LuCI services store a shadow-password
                        # reference and the path of a key generated on first
                        # boot. Neither is a baked-in credential. The scan of
                        # actual key files above still rejects embedded keys.
                        key = match.group(1).lower()
                        reference = (name == 'etc/config/rpcd' and key == 'password'
                                     and value in ("'$p$root'", '"$p$root"')) or (
                            name == 'etc/config/uhttpd' and key == 'key'
                            and value in ('/etc/uhttpd.key', "'/etc/uhttpd.key'", '"/etc/uhttpd.key"'))
                        references += bool(reference)
                        literal_count += not reference
    return {'account_files_inspected': account_files,
            'embedded_account_password_count': hash_count,
            'root_shadow_is_placeholder': root_placeholder,
            'config_files_scanned': config_files,
            'nonempty_literal_credential_count': literal_count,
            'runtime_credential_references': references,
            'private_key_candidate_count': private_count,
            'authorized_keys_entry_count': authorized_count}


def inspect_ethernet_base(root, files, expected_rtk, check):
    required = {
        'sbin/netifd', 'usr/sbin/dropbear', 'usr/sbin/uhttpd', 'sbin/rpcd',
        'usr/sbin/rtk_factory', 'www/cgi-bin/luci',
        'www/luci-static/resources/view/network/interfaces.js',
        'www/luci-static/resources/view/system/flash.js',
        'etc/init.d/factory-mac', 'etc/config/network', 'libexec/hg1-factory-reset',
    }
    check('ethernet_management_files_present', required <= files.keys(),
          missing=sorted(required - files.keys()))
    if not required <= files.keys():
        return
    links = {'S19dropbear': 'dropbear', 'S50uhttpd': 'uhttpd', 'S07factory-mac': 'factory-mac'}
    check('management_services_enabled', all(
        'etc/rc.d/' + link in files and target_path(root, 'etc/rc.d/' + link) == root / 'etc/init.d' / service
        for link, service in links.items()))
    network = root_read(root, 'etc/config/network')
    defaults = root_read(root, 'etc/uci-defaults/10-hg1-validation')
    policy_src = ROOT / 'package/utils/tenda-hg1-port-policy/files/10-hg1-validation'
    check('lan_management_default', b'br-lan' in network and b'eth0' in network and
          defaults == policy_src.read_bytes() and b'192.168.1.1' in defaults)
    check('wan_disabled_by_default', b"network.wan.proto='none'" in defaults and
          b'uci -q delete network.wan.auto' in defaults)
    policy_init = ROOT / 'package/utils/tenda-hg1-port-policy/files/hg1-network.init'
    check('optional_optical_policy_loaded_only_with_driver',
          root_read(root, 'etc/init.d/hg1-network') == policy_init.read_bytes() and
          b'[ -d /sys/module/luna_gpon ] || return 0' in policy_init.read_bytes())
    check('kernel_storage_and_reset_hooks_present', all(
        name in files for name in ('lib/preinit/79_hg1_overlay',
                                   'lib/preinit/81_hg1_factory_reset',
                                   'sbin/factoryreset')))
    reset = ROOT / 'package/utils/tenda-hg1-factory-reset/files/factory-reset'
    check('reset_keeps_optional_packages', root_read(root, 'libexec/hg1-factory-reset') == reset.read_bytes())
    reset_state = 'etc/init.d/factory-reset-state'
    reset_link = 'etc/rc.d/S96factory-reset-state'
    check('factory_reset_state_service_enabled',
          reset_link in files and target_path(root, reset_link) == root / reset_state and
          root_read(root, reset_state) == (reset.parent / 'factory-reset-state').read_bytes())
    reserve_hook = 'lib/apk/commit_hooks.d/20-hg1-reset-reserve'
    check('apk_factory_reset_reserve_hook_present',
          reserve_hook in files and bool((root / reserve_hook).stat().st_mode & 0o111) and
          root_read(root, reserve_hook) == (reset.parent / 'apk-reset-reserve').read_bytes())
    boot = root_read(root, 'etc/init.d/boot')
    reset_library = root_read(root, 'lib/functions/hg1-factory-reset.sh')
    check('factory_defaults_replay_from_ram',
          b'( uci_apply_defaults ) && hg1_reset_finish' in boot and
          b'mount -o bind "$HG1_RESET_DEFAULTS" /etc/uci-defaults' in reset_library)
    check('firmware_helper_files_present',
          all(name in files for name in (*UPGRADE_HANDOFF, 'sbin/sysupgrade')))
    check('hg1_update_helpers_match_sources', upgrade_handoff_matches(root, files))
    factory = root_read(root, 'usr/sbin/rtk_factory')
    meta = elf_metadata(factory)
    check('factory_reader_matches_build', expected_rtk is not None and factory == expected_rtk and
          bool(re.fullmatch(r'/lib/ld-musl-mips(?:-sf)?\.so\.1', meta['interpreter'] or '')),
          sha256=hashlib.sha256(factory).hexdigest())
    init = ROOT / 'package/utils/gpon-provision/files/hg1-factory-mac.init'
    check('factory_mac_initialization', root_read(root, 'etc/init.d/factory-mac') == init.read_bytes()
          and 'lib/functions/onu-identity.sh' in files)
    optional = ('gpon-provision', 'kmod-hg1-gpon', 'omci-mib', 'luci-app-hg1',
                'ont-mongoose', 'tenda-hg1-gateway-services', 'tenda-hg1-iptv',
                'tenda-hg1-sip-proxy', 'kmod-hg1-sip-nat')
    optional_installed = [name for name in optional if 'lib/apk/packages/' + name + '.list' in files]
    check('optional_software_absent', not optional_installed, installed=optional_installed)
    check('sip_proxy_decompressor_present', 'usr/bin/unxz' in files)
    check('sip_executable_staged_without_service',
          'usr/libexec/hg1-siproxd.xz' in files and 'etc/init.d/hg1-sip-proxy' not in files)
    helpers = root_read(root, 'usr/share/firewall4/helpers')
    check('sip_helper_is_explicit', b"option module 'nf_conntrack_sip'\n\toption automatic '0'" in helpers)
    iptv_policy = ROOT / 'package/utils/tenda-hg1-port-policy/files/hg1_iptv.uc'
    check('iptv_policy_available_without_runtime',
          root_read(root, 'usr/share/ucode/hg1_iptv.uc') == iptv_policy.read_bytes() and
          'usr/libexec/hg1-omcproxy' not in files and 'etc/init.d/hg1-iptv' not in files)
    optical = [path for path in files if PurePosixPath(path).name in
               ('luna_gpon.ko', 'gpon_provision', '06-luna_gpon', 'luna-gpon', 'hg1-rtl8290b.bin')]
    check('optical_module_and_autostart_absent', not optical, optical=optical)


def inspect_tree(root, expected_httpd=None, expected_rtk=None, ethernet_base=False):
    checks = []
    def check(name, passed, **facts):
        checks.append({'check': name, 'passed': bool(passed), 'facts': facts})
    files = inventory(root)
    policy = bounded_regular(POLICY).decode('utf-8')
    check('policy_exclusion_manifest', all(name in policy for name in REMOVED),
          expected_exclusions=len(REMOVED))
    installed = [name for name in REMOVED if name in files]
    services = [name for name in files if name.startswith('etc/rc.d/')
                and any(PurePosixPath(name).name.endswith(s) for s in FORBIDDEN_SERVICES)]
    check('inherited_bench_files_absent', not installed and not services,
          forbidden_paths_present=installed, forbidden_service_links=services)
    cwmp = [name for name in files if PurePosixPath(name).name in ('onu-cwmp', 'cwmp')]
    check('unrequested_remote_management_absent', not cwmp, forbidden_paths_present=cwmp)
    wifi = [name for name in files if name.startswith('lib/firmware/rtlwifi/')
            or re.search(r'(^|/)(?:rtl8192|rtl8188)[^/]*\.(?:ko|bin)$', name)]
    check('wifi_blobs_absent', not wifi, forbidden_artifact_count=len(wifi))
    package_runtime = ('usr/bin/apk', 'bin/uclient-fetch',
                       'usr/libexec/package-manager-call',
                       'www/luci-static/resources/view/package-manager.js')
    missing_package_runtime = [name for name in package_runtime if name not in files]
    keys = [name for name in files if name.startswith('etc/apk/keys/')
            and stat.S_ISREG(files[name].st_mode)]
    feeds = root_read(root, 'etc/apk/repositories.d/distfeeds.list').decode('utf-8')
    active_feeds = [line for line in feeds.splitlines() if line.strip() and not line.lstrip().startswith('#')]
    check('signed_package_installation_available', not missing_package_runtime and bool(keys) and not active_feeds,
          missing_files=missing_package_runtime, trusted_public_key_count=len(keys),
          active_rolling_feeds=active_feeds, matching_local_packages_supported=True)
    modules = network_module_facts(root, files)
    check('hg1_network_modules_and_dependencies', modules['all_required_and_dependencies_resolved'], **modules)
    boot = network_boot_facts(root, files, modules)
    check('hg1_network_modules_boot_before_netifd', boot['boot_load_before_netifd_configured'], **boot)
    power_led_modules = [m for m in modules['inspected_modules']
                         if m['name'].replace('-', '_') == 'leds_gpio']
    power_led_boot = 'etc/modules-boot.d/60-leds-gpio'
    check('power_led_standard_module_and_boot_loading', len(power_led_modules) == 1
          and power_led_boot in files
          and b'leds-gpio' in root_read(root, power_led_boot).split(),
          module_count=len(power_led_modules), boot_file=power_led_boot)
    private = credential_facts(root, files)
    check('no_embedded_credentials', private['account_files_inspected'] == 2
          and private['root_shadow_is_placeholder']
          and not any(private[k] for k in ('embedded_account_password_count',
                                          'nonempty_literal_credential_count',
                                          'private_key_candidate_count',
                                          'authorized_keys_entry_count')), **private)
    if ethernet_base:
        inspect_ethernet_base(root, files, expected_rtk, check)
        return {'checks': checks, 'passed': all(c['passed'] for c in checks),
                'rootfs_entries': len(files)}
    required = ('usr/sbin/ont-httpd', 'etc/init.d/ont-mongoose',
                'lib/preinit/79_hg1_overlay', 'etc/uci-defaults/10-hg1-validation',
                'etc/init.d/gpon_provision', 'usr/sbin/rtk_factory')
    missing_required = [name for name in required if name not in files]
    check('required_port_files_present', not missing_required,
          missing_files=missing_required)
    if missing_required:
        return {'checks': checks, 'passed': False, 'rootfs_entries': len(files),
                'remaining_checks_skipped': 'required_port_files_missing'}
    app = root_read(root, 'usr/sbin/ont-httpd')
    app_mode = target_path(root, 'usr/sbin/ont-httpd').stat().st_mode
    app_executable = stat.S_ISREG(app_mode) and bool(app_mode & 0o111)
    elf = elf_metadata(app)
    interpreter = elf['interpreter'] or ''
    musl = bool(re.fullmatch(r'/lib/ld-musl-mips(?:-sf)?\.so\.1', interpreter))
    loader_present = False
    if musl:
        try:
            loader_present = bool(root_read(root, interpreter))
        except (OSError, InspectionError):
            pass
    missing = []
    for needed in elf['needed']:
        found = False
        for directory in ('lib', 'usr/lib'):
            try:
                found = bool(root_read(root, directory + '/' + needed))
                if found:
                    break
            except (OSError, InspectionError):
                pass
        if not found:
            missing.append(needed)
    vendor_libs = [name for name in files if re.search(r'(^|/)lib(?:mib|rtk|apmib|uClibc)[^/]*', name)]
    vendor_needed = [name for name in elf['needed'] if re.match(r'lib(?:mib|rtk|apmib|uClibc)', name)]
    check('ont_httpd_mips_musl', musl and loader_present and not missing and app_executable,
          **elf, interpreter_present=loader_present, missing_dependencies=missing,
          executable=app_executable, sha256=hashlib.sha256(app).hexdigest())
    if expected_httpd is not None:
        check('ont_httpd_matches_expected_build', app == expected_httpd,
              expected_sha256=hashlib.sha256(expected_httpd).hexdigest(),
              actual_sha256=hashlib.sha256(app).hexdigest())
    check('no_vendor_sdk_dependencies', not vendor_libs and not vendor_needed,
          vendor_library_file_count=len(vendor_libs), vendor_needed_count=len(vendor_needed))
    expected_www = sorted(p.relative_to(WWW).as_posix() for p in WWW.rglob('*') if p.is_file())
    missing_www, changed_www = [], []
    for name in expected_www:
        try:
            actual = root_read(root, 'www/ont/' + name)
        except (OSError, InspectionError):
            missing_www.append(name)
            continue
        if actual != bounded_regular(WWW / name):
            changed_www.append(name)
    check('mongoose_ui_matches_sources', bool(expected_www) and not missing_www and not changed_www,
          expected_files=len(expected_www), missing_files=missing_www, differing_files=changed_www)
    init = root_read(root, 'etc/init.d/ont-mongoose').decode('utf-8')
    enabled = False
    try:
        enabled = target_path(root, 'etc/rc.d/S95ont-mongoose') == root / 'etc/init.d/ont-mongoose'
    except (OSError, InspectionError):
        pass
    legacy_config = root_read(root, 'etc/config/ont_mongoose').decode('utf-8')
    check('optional_mongoose_disabled_by_default', 'USE_PROCD=1' in init
          and 'procd_set_param command /usr/sbin/ont-httpd' in init and enabled
          and 'config_get_bool enabled main enabled 0' in init
          and "option enabled '0'" in legacy_config and "option port '8080'" in legacy_config
          and bool(files['etc/init.d/ont-mongoose'].st_mode & 0o111),
          procd_init_present=True, start_link_resolves=enabled, enabled_by_default=False)
    luci_required = ('usr/sbin/uhttpd', 'sbin/rpcd', 'usr/bin/ucode',
                     'www/cgi-bin/luci', 'www/luci-static/resources/luci.js',
                     'www/luci-static/resources/view/network/interfaces.js',
                     'www/luci-static/resources/view/firewall/zones.js',
                     'www/luci-static/resources/view/system/flash.js',
                     'www/luci-static/resources/protocol/pppoe.js',
                     'usr/share/rpcd/ucode/hg1',
                     'usr/share/rpcd/acl.d/luci-app-hg1.json',
                     'usr/share/luci/menu.d/luci-app-hg1.json',
                     'etc/uci-defaults/95-hg1-luci')
    check('luci_management_stack_present', all(p in files for p in luci_required),
          missing_files=[p for p in luci_required if p not in files])
    for binary in ('usr/sbin/uhttpd', 'sbin/rpcd', 'usr/bin/ucode'):
        if binary in files:
            metadata = elf_metadata(root_read(root, binary))
            check('luci_binary_' + PurePosixPath(binary).name,
                  metadata['machine'] == 'MIPS' and metadata['interpreter'] == interpreter,
                  elf=metadata)
    hg1_luci = ROOT / 'package/utils/luci-app-hg1'
    matches = {
        'usr/share/rpcd/ucode/hg1': 'root/hg1.uc',
        'usr/share/rpcd/acl.d/luci-app-hg1.json': 'root/acl.json',
        'usr/share/luci/menu.d/luci-app-hg1.json': 'root/menu.json',
        'etc/uci-defaults/95-hg1-luci': 'root/95-hg1-luci',
    }
    for p in (hg1_luci / 'htdocs').glob('*'):
        matches['www/luci-static/resources/view/hg1/' + p.name] = 'htdocs/' + p.name
    matches['www/luci-static/resources/view/system/led-trigger/switch-link.js'] = 'root/led-trigger/switch-link.js'
    check('hg1_luci_matches_sources', all(p in files and root_read(root, p) ==
          (hg1_luci / source).read_bytes() for p, source in matches.items()))
    overlay = root_read(root, 'lib/preinit/79_hg1_overlay').decode('utf-8')
    check('hg1_persistent_overlay_hook', all(s in overlay for s in (
          'mount_root()', 'rootfs_data', '/sbin/mount_root "$@"'))
          and 'hg1_overlay_root_ready' in overlay and '/sbin/mount_root ram' in overlay
          and 'lib/preinit/79_hg1_ram_overlay' not in files,
          hook_present=True)
    defaults = root_read(root, 'etc/uci-defaults/10-hg1-validation').decode('utf-8')
    check('hg1_isolated_defaults', all(s in defaults for s in (
          'tenda,hg1', 'uci -q delete network.wan.auto', "network.wan6.auto='0'",
          'flow_offloading=0', 'flow_offloading_hw=0', 'ttylogin=1')),
          defaults_present=True)
    datapath_files = {
        'usr/sbin/hg1-network': 'hg1-network',
        'usr/sbin/hg1-vlan': 'hg1-vlan',
        'usr/libexec/hg1-vlan-render.uc': 'hg1-vlan-render.uc',
        'etc/init.d/hg1-network': 'hg1-network.init',
        'usr/sbin/hg1-half-bridge': 'hg1-half-bridge',
        'etc/init.d/hg1-half-dhcp': 'hg1-half-dhcp.init',
        'etc/hotplug.d/iface/98-hg1-half-bridge': '98-hg1-half-bridge',
        'lib/upgrade/keep.d/hg1-package-history': 'package-history.keep',
        'etc/config/hg1': 'hg1.config',
    }
    for part in ('chain', 'forward', 'srcnat', 'dstnat'):
        template = f'half-bridge-{part}.nft'
        datapath_files['usr/share/hg1/' + template] = template
    datapath_match = all(name in files and root_read(root, name) == (
        ROOT / 'package/utils/tenda-hg1-port-policy/files' / source).read_bytes()
        for name, source in datapath_files.items())
    check('hg1_datapath_policy_matches_sources', datapath_match)
    services = ROOT / 'package/utils/tenda-hg1-gateway-services/files'
    check('hg1_gateway_services_matches_sources', all(name in files and
          root_read(root, name) == (services / source).read_bytes() for name, source in {
              'etc/config/hg1_services': 'hg1_services',
              'etc/init.d/hg1-iptv': 'hg1-iptv.init',
              'usr/libexec/hg1-services-plan.uc': 'hg1-services-plan.uc',
          }.items()) and 'usr/libexec/hg1-omcproxy' in files)
    provision = root_read(root, 'etc/init.d/gpon_provision').decode('utf-8')
    check('hg1_per_unit_optical_provisioning', all(s in provision for s in (
          'hg1_optics_blocked()', 'if hg1_optics_blocked;', 'hg1_start_optics', 'hg1_optics_export', 'HG1_RUNTIME',
          'hg1_stage_identity', 'hg1_guards_set', 'hg1_optics_plan'))
          and provision == (ROOT / 'package/utils/gpon-provision/files/gpon_provision.init').read_text(),
          guard_present=True)
    version_helper = 'lib/functions/onu-software-version.sh'
    check('automatic_omci_software_version_helper', version_helper in files
          and root_read(root, version_helper) == (ROOT /
              'package/utils/gpon-provision/files/onu-software-version.sh').read_bytes()
          and '. /lib/functions/onu-software-version.sh' in provision
          and 'value=$(onu_software_version 2>/dev/null)' in provision
          and bool(re.fullmatch(rb'r[0-9]+-[0-9a-fA-F]{7,64}(?:-dirty)?\n?',
                                root_read(root, 'etc/openwrt_version'))))
    check('hg1_update_helpers_match_sources', upgrade_handoff_matches(root, files))
    factory = root_read(root, 'usr/sbin/rtk_factory')
    factory_meta = elf_metadata(factory)
    factory_missing = []
    for needed in factory_meta['needed']:
        found = False
        for directory in ('lib', 'usr/lib'):
            try:
                found = bool(root_read(root, directory + '/' + needed))
                if found:
                    break
            except (OSError, InspectionError):
                pass
        if not found:
            factory_missing.append(needed)
    check('hg1_factory_adapter_mips_and_dependencies',
          bool(target_path(root, 'usr/sbin/rtk_factory').stat().st_mode & 0o111)
          and b'hg1_optics_plan\0' in factory and b'rtl8290b-hg1-v1' in factory
          and factory_meta['interpreter'] == interpreter and not factory_missing
          and set(factory_meta['needed']).issubset({'libc.so', 'libgcc_s.so.1', 'libz.so.1'}),
          elf=factory_meta, missing_dependencies=factory_missing)
    check('hg1_factory_adapter_build_identity', expected_rtk is not None and factory == expected_rtk,
          sha256=hashlib.sha256(factory).hexdigest(), bytes=len(factory))
    mib = root_read(root, 'usr/sbin/omci-mib')
    mib_parts = list(ROOT.glob('build_dir/target-*/omci-mib-*/ipkg-*/omci-mib/usr/sbin/omci-mib'))
    mib_src = ROOT / 'package/utils/omci-mib/files'
    check('omci_mib_cli_and_saved_profile',
          len(mib_parts) == 1 and mib == mib_parts[0].read_bytes()
          and elf_metadata(mib)['interpreter'] == interpreter
          and target_path(root, 'etc/omci-mib.conf').stat().st_mode & 0o777 == 0o600
          and root_read(root, 'etc/omci-mib.conf') == (mib_src / 'omci-mib.conf').read_bytes()
          and root_read(root, 'etc/init.d/omci-mib') == (mib_src / 'omci-mib.init').read_bytes()
          and root_read(root, 'lib/upgrade/keep.d/omci-mib') == b'/etc/omci-mib.conf\n',
          sha256=hashlib.sha256(mib).hexdigest(), bytes=len(mib))
    return {'checks': checks, 'passed': all(c['passed'] for c in checks),
            'rootfs_entries': len(files)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('rootfs', type=Path, help='unsigned standalone SquashFS payload')
    parser.add_argument('--unsquashfs', type=Path, help='host tool; defaults to staged unsquashfs4/unsquashfs or PATH')
    parser.add_argument('--expected-httpd', type=Path,
                        help='compare installed executable with this packaged MIPS binary')
    parser.add_argument('--expected-rtk', type=Path,
                        help='compare installed HG1 factory adapter with its packaged binary')
    parser.add_argument('--ethernet-base', action='store_true',
                        help='require Ethernet management and an empty optical package set')
    args = parser.parse_args()
    report = {'schema_version': 1, 'inspection_completed': False, 'passed': False,
              'scope': 'offline SquashFS extraction and static ELF/filesystem inspection; no target execution, hardware or flash',
              'credentials_policy': 'counts only; no credential contents, account password hashes, private keys or raw tool output',
              'limitations': ['No boot, Ethernet, GPON or hardware qualification',
                              'No kernel/DT inspection; optical boot flags are checked separately',
                              'Credential scan covers account fields, known config literals, named host keys and PEM key blocks']}
    try:
        expected_httpd = bounded_regular(args.expected_httpd, 16 * 1024 * 1024) if args.expected_httpd else None
        expected_rtk = bounded_regular(args.expected_rtk, 16 * 1024 * 1024) if args.expected_rtk else None
        report['expected_httpd_comparison_requested'] = expected_httpd is not None
        if expected_httpd is None and not args.ethernet_base:
            report['limitations'].append('No expected application supplied; binary build identity is not established')
        raw = bounded_regular(args.rootfs)
        if raw[:4] != b'hsqs':
            raise InspectionError('input_not_little_endian_squashfs')
        report['rootfs_bytes'] = len(raw)
        report['rootfs_sha256'] = hashlib.sha256(raw).hexdigest()
        tool = args.unsquashfs
        if tool is None:
            candidates = [ROOT / 'staging_dir/host/bin' / name
                          for name in ('unsquashfs4', 'unsquashfs')]
            tool = next((p for p in candidates if p.is_file()), None) or shutil.which('unsquashfs')
        if tool is None:
            raise InspectionError('host_unsquashfs_not_found')
        tool = Path(tool).resolve()
        report['host_extractor'] = tool.name
        with tempfile.TemporaryDirectory(prefix='hg1-rootfs-inspect-') as temporary:
            temporary = Path(temporary)
            image = temporary / 'input.squashfs'
            image.write_bytes(raw)
            root = temporary / 'rootfs'
            special = list_special_entries(tool, image)
            report['special_entries_not_extracted'] = special
            command = [str(tool), '-no-progress', '-no-xattrs', '-processors', '1', '-d', str(root)]
            if special:
                exclusions = temporary / 'special-entries.txt'
                exclusions.write_text(''.join(entry['path'] + '\n' for entry in special))
                command += ['-no-wildcards', '-exclude-file', str(exclusions)]
            command += [str(image)]
            result = subprocess.run(command, capture_output=True, timeout=60,
                                    env=dict(os.environ, LC_ALL='C'))
            if result.returncode:
                raise InspectionError('host_unsquashfs_extraction_failed')
            report.update(inspect_tree(root, expected_httpd, expected_rtk, args.ethernet_base))
        report['inspection_completed'] = True
    except InspectionError as error:
        report['error'] = str(error)
    except (OSError, ValueError, KeyError, UnicodeError, struct.error, subprocess.SubprocessError) as error:
        report['error'] = 'inspection_' + type(error).__name__
    print(json.dumps(report, indent=2, sort_keys=True))
    return 0 if report['inspection_completed'] and report['passed'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
