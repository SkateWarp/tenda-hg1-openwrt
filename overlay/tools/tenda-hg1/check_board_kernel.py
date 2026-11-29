#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check the compiled HG1 DT and effective kernel config entirely offline.

This inspects existing build outputs. It does not build, boot, sign or install
anything. A passing report establishes these static contracts, not hardware
compatibility, runtime memory sufficiency or image-bank fit.
"""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import sys

from flash_layout import KERNEL_LIMIT, LAYOUT, PARTITIONS, ROOTFS_LIMIT

ROOT = Path(__file__).resolve().parents[2]
KDIR = ROOT / 'build_dir/target-mips_mips32_musl/linux-realtek-luna_taroko'
PREINIT = ROOT / 'target/linux/realtek-luna/base-files/lib/preinit/79_hg1_overlay'
REQUIRED = (
    'REALTEK_LUNA', 'CPU_BIG_ENDIAN', 'CPU_MIPS32_R1', 'OF', 'OF_RESERVED_MEM',
    'MIPS_RAW_APPENDED_DTB', 'MIPS_CMDLINE_DTB_EXTEND', 'MTD', 'MTD_LUNA_NOR',
    'MTD_LUNA_NOR_WRITE', 'LUNA_HG1_OPTICS', 'JFFS2_FS', 'JFFS2_ZLIB', 'MTD_OF_PARTS', 'MTD_BLOCK', 'BLOCK',
    'SQUASHFS', 'SQUASHFS_XZ', 'SQUASHFS_COMPILE_DECOMP_SINGLE',
    'SQUASHFS_DECOMP_SINGLE', 'TMPFS', 'TMPFS_XATTR', 'OVERLAY_FS',
    'RTL9602C_ETH', 'LUNA_GPON', 'GPON_CORE', 'LUNA_ETH_MIB', 'NET', 'INET',
    'UNIX', 'PROC_FS', 'SYSFS', 'BINFMT_ELF', 'BINFMT_SCRIPT', 'GPIOLIB', 'GPIO_LUNA',
)
FORBIDDEN = (
    'SECTION_MISMATCH_WARN_ONLY',
    'MTD_CMDLINE_PARTS', 'MTD_PARTITIONED_MASTER', 'MTD_CFI', 'MTD_JEDECPROBE',
    'MTD_ROM', 'MTD_PHYSMAP', 'MTD_ONU_CRASHLOG', 'MTD_PHRAM', 'MTD_RAM', 'MTD_SLRAM',
    'MTD_MTDRAM', 'MTD_BLOCK2MTD', 'MTD_RAW_NAND', 'MTD_UBI',
    'MIPS_CMDLINE_FROM_DTB', 'MIPS_CMDLINE_FROM_BOOTLOADER',
    'CMDLINE_BOOL', 'CMDLINE_OVERRIDE',
    'SQUASHFS_DECOMP_MULTI', 'SQUASHFS_DECOMP_MULTI_PERCPU',
    'GPIO_CDEV', 'GPIO_CDEV_V1', 'GPIO_SYSFS', 'GPIO_SYSFS_LEGACY',
)


def parse_dtb(data):
    """Read v17 flattened DT tokens with bounds checks; preserve node order."""
    if len(data) < 40 or len(data) > 1024 * 1024:
        raise ValueError('DTB size outside supported bounds')
    magic, total, off_struct, off_strings, _, version, _, _, strsize, stsize = (
        struct.unpack_from('>10I', data))
    if magic != 0xd00dfeed or version != 17 or total > len(data):
        raise ValueError('Invalid or unsupported DTB header')
    if (off_struct + stsize > total or off_strings + strsize > total
            or off_struct < 40 or off_strings < 40):
        raise ValueError('DTB block outside bounds')
    strings, tree = data[off_strings:off_strings + strsize], {}
    pos, end, stack = off_struct, off_struct + stsize, []
    while pos + 4 <= end:
        token = struct.unpack_from('>I', data, pos)[0]
        pos += 4
        if token == 1:
            stop = data.find(b'\0', pos, end)
            if stop < 0:
                raise ValueError('Unterminated DT node name')
            name = data[pos:stop].decode('ascii')
            if '/' in name or (not stack and name):
                raise ValueError('Invalid DT node name')
            path = '/' if not stack else stack[-1].rstrip('/') + '/' + name
            if path in tree:
                raise ValueError('Duplicate DT node')
            tree[path] = {}
            stack.append(path)
            pos = (stop + 4) & ~3
        elif token == 2:
            if not stack:
                raise ValueError('Unbalanced DT node end')
            stack.pop()
        elif token == 3:
            if not stack or pos + 8 > end:
                raise ValueError('Invalid DT property')
            size, nameoff = struct.unpack_from('>II', data, pos)
            pos += 8
            stop = strings.find(b'\0', nameoff)
            if nameoff >= len(strings) or stop < 0 or pos + size > end:
                raise ValueError('DT property outside bounds')
            name = strings[nameoff:stop].decode('ascii')
            if name in tree[stack[-1]]:
                raise ValueError('Duplicate DT property')
            tree[stack[-1]][name] = data[pos:pos + size]
            pos = (pos + size + 3) & ~3
        elif token == 4:
            pass
        elif token == 9:
            if stack or '/' not in tree:
                raise ValueError('Unbalanced DT end')
            return tree
        else:
            raise ValueError('Unknown DT token')
    raise ValueError('DT end token missing')


def cells(value):
    if len(value) % 4:
        raise ValueError('DT cells are not 32-bit aligned')
    return list(struct.unpack('>' + 'I' * (len(value) // 4), value))


def strings(value):
    return value.rstrip(b'\0').decode('ascii').split('\0') if value else []


def parse_config(data):
    values = {}
    for line in data.decode('ascii').splitlines():
        match = re.fullmatch(r'CONFIG_([A-Z0-9_]+)=(.*)', line)
        disabled = re.fullmatch(r'# CONFIG_([A-Z0-9_]+) is not set', line)
        if match:
            values[match[1]] = match[2]
        elif disabled:
            values[disabled[1]] = 'n'
    return values


def overlay_dispatch(source):
    # Run the wrapper with the board, migration and mount boundaries replaced.
    # No /sbin/mount_root, target executable, mount or block device is invoked.
    script = source.replace('/sbin/mount_root', 'fake_mount_root')
    script += r'''
hg1_overlay_board() { [ "$TEST_BOARD" = tenda,hg1 ]; }
hg1_restore_saved_config() { printf 'restore\n'; [ "$TEST_STATE" != invalid ]; }
hg1_overlay_root_ready() { [ "$TEST_STATE" = ready ] || [ "$TEST_RAM" = 1 ]; }
fake_mount_root() {
    printf '%s\n' "$*"
    if [ "$1" = ram ]; then TEST_RAM=1; fi
}
TEST_BOARD="$1"; TEST_STATE="$2"; TEST_RAM=0
shift 2
mount_root "$@"
'''
    outcomes = []
    for board, args, state, expected in (
        ('tenda,hg1', [], 'ready', 'restore\n'),
        ('tenda,hg1', ['start'], 'ready', 'restore\nstart'),
        ('tenda,hg1', ['start'], 'invalid', 'restore\nram'),
        ('tenda,hg1', ['start'], 'unmounted', 'restore\nstart\nram'),
        ('tenda,hg1', ['done'], 'ready', 'done'),
        ('test,other', [], 'ready', ''),
        ('test,other', ['start'], 'ready', 'start'),
    ):
        result = subprocess.run(['/bin/sh', '-c', script, 'hg1-overlay-test',
                                 board, state, *args], capture_output=True, text=True)
        outcomes.append({'board': board, 'arguments': args, 'restore_state': state,
                         'pass': result.returncode == 0
                         and result.stdout == expected + '\n'})
    return outcomes


def inspect(tree, config, overlay_source, optical_module=False):
    checks, facts = [], {}
    def check(name, passed, observed=None):
        item = {'name': name, 'pass': bool(passed)}
        if observed is not None:
            item['observed'] = observed
        checks.append(item)
    def prop(path, name):
        return tree.get(path, {}).get(name, b'')
    def children(path):
        prefix = path.rstrip('/') + '/'
        return [p for p in tree if p.startswith(prefix)
                and '/' not in p[len(prefix):]]

    check('board_compatible', strings(prop('/', 'compatible')) ==
          ['tenda,hg1', 'realtek,rtl9602c'])
    flash = '/flash@14000000'
    partition_path = flash + '/partitions'
    check('single_fixed_partition_table', [p for p in tree
          if 'fixed-partitions' in strings(prop(p, 'compatible'))] == [partition_path])
    check('flash_is_8MiB_checked_nor', strings(prop(flash, 'compatible')) == ['realtek,luna-spi-nor']
          and cells(prop(flash, 'reg')) == [0x14000000, 0x800000, 0x18001200, 0x10]
          and cells(prop(flash, 'erase-size')) == [0x1000])
    parts = []
    for index, path in enumerate(children(partition_path)):
        label = strings(prop(path, 'label'))
        span = cells(prop(path, 'reg'))
        parts.append({'mtd_index': index, 'label': label[0] if len(label) == 1 else '',
                      'reg': span, 'read_only': 'read-only' in tree[path]})
    check('exact_single_slot_mtd_order', [(p['label'], *p['reg']) for p in parts]
          == list(PARTITIONS), parts)
    check('boot_env_factory_read_only_firmware_and_overlay_writable', len(parts) == 7
          and [p['read_only'] for p in parts] == [True, True, True, True, False, False, False])
    check('no_dt_subpartitions', not any(children(p) for p in children(partition_path)))
    root_tokens = ('rootfs', config.get('MTD_SPLIT_FIRMWARE_NAME', '"firmware"').strip('"'))
    check('no_rootfs_autoselection_or_split_trigger', not any(
        'linux,rootfs' in props or any(s in root_tokens for s in strings(props.get('label', b'')))
        for props in tree.values()))
    flash_nodes = [p for p in tree if any(s in (
        'mtd-rom', 'cfi-flash', 'jedec,spi-nor', 'realtek,luna-spi-nor')
        for s in strings(prop(p, 'compatible')))]
    check('single_declared_flash_device', flash_nodes == [flash], flash_nodes)

    memory = [p for p in tree if strings(prop(p, 'device_type')) == ['memory']]
    expected_memory = [0, 0x16ff000, 0x1800000, 0x6ff000]
    check('ram_spans_30712KiB', memory == ['/memory@0']
          and cells(prop('/memory@0', 'reg')) == expected_memory)
    reservations = children('/reserved-memory')
    expected_reserved = [[0x16ff000, 0x101000], [0x1eff000, 0x101000]]
    check('pbo_reservations_2056KiB_no_map',
          [cells(prop(p, 'reg')) for p in reservations] == expected_reserved
          and all('no-map' in tree[p] for p in reservations))
    refs = cells(prop('/gpon', 'memory-region'))
    phandles = {cells(props['phandle'])[0]: path for path, props in tree.items()
                if 'phandle' in props and len(props['phandle']) == 4}
    check('pbo_upstream_downstream_order',
          [cells(prop(phandles.get(ref, ''), 'reg')) for ref in refs]
          == list(reversed(expected_reserved)))
    facts['ram'] = {'physical_bytes': 0x2000000, 'usable_dt_bytes': 30712 * 1024,
                    'reserved_bytes': 2056 * 1024, 'runtime_available_bytes': None}

    args = strings(prop('/chosen', 'bootargs'))
    args = args[0].split() if len(args) == 1 else []
    required_args = {'ro', 'rootfstype=squashfs', 'luna_gpon.gpon_hold=1',
                     'luna_gpon.laser_off=1', 'luna_gpon.skip_bosa=1'}
    check('bootloader_retains_root_bank_selection', not any(a.startswith((
        'root=', 'mtdparts=', 'phram=')) for a in args)
          and config.get('MIPS_CMDLINE_DTB_EXTEND') == 'y')
    check('optical_hold_and_ro_bootargs', required_args.issubset(args))
    check('optical_dt_inhibit_and_shared_gpon_enabled', 'realtek,laser-off' in tree.get('/gpon', {})
          and strings(prop('/gpon', 'status')) == ['okay'])
    nic = '/ethernet@18012000'
    panel = nic + '/switch-leds'
    gpon = tree.get('/gpon', {})
    legacy_keys = ('realtek,port-leds', 'realtek,port-led-ports',
                   'realtek,port-led-names', 'realtek,pon-led', 'realtek,los-led')
    if config.get('RTL9602C_SWITCH_PANEL') == 'y':
        controller = cells(prop('/gpon', 'realtek,panel-controller'))
        panel_map = (len(controller) == 1 and phandles.get(controller[0]) == panel
                     and strings(prop(panel, 'compatible')) == ['realtek,rtl9602c-switch-panel']
                     and strings(prop(panel, 'status')) in ([], ['okay'], ['ok'])
                     and cells(prop(panel, 'realtek,port-led')) == [1, 2, 1]
                     and cells(prop(panel, 'realtek,optical-leds')) == [6, 15]
                     and not any(key in gpon for key in legacy_keys))
    else:
        panel_map = (panel not in tree and 'realtek,panel-controller' not in gpon
                     and cells(prop('/gpon', 'realtek,port-leds')) == [1, 2]
                     and cells(prop('/gpon', 'realtek,port-led-ports')) == [1]
                     and strings(prop('/gpon', 'realtek,port-led-names')) == ['lan']
                     and cells(prop('/gpon', 'realtek,pon-led')) == [6]
                     and cells(prop('/gpon', 'realtek,los-led')) == [15])
    check('board_panel_led_map', panel_map and config.get('LEDS_TRIGGERS') == 'y'
          and 'realtek,pon-led-registration-only' in gpon
          and not any(arg.startswith('luna_gpon.gpon_leds=') for arg in args))
    disable = cells(prop('/pon-optics', 'tx-disable-gpios'))
    power = cells(prop('/pon-optics', 'tx-power-gpios'))
    gpio = phandles.get(disable[0], '') if len(disable) == 3 else ''
    check('dump_derived_optics_wiring',
          cells(prop('/pon-optics', 'realtek,i2c-bus')) == [1]
          and len(disable) == 3 and disable[1:] == [13, 0]
          and len(power) == 3 and power == [disable[0], 0, 1]
          and 'realtek,luna-gpio' in strings(prop(gpio, 'compatible'))
          and cells(prop(gpio, 'reg')) == [0x18003300, 0x1c, 0x1b000048, 4])
    lamp = cells(prop('/leds/power', 'gpios'))
    lamp_gpio = phandles.get(lamp[0], '') if len(lamp) == 3 else ''
    check('power_led_uses_standard_driver_and_separate_gpio_bank',
          strings(prop('/leds', 'compatible')) == ['gpio-leds']
          and strings(prop('/leds/power', 'label')) == ['green:power']
          and len(lamp) == 3 and lamp[1:] == [9, 1]
          and len(disable) == 3 and lamp[0] != disable[0]
          and 'realtek,luna-gpio' in strings(prop(lamp_gpio, 'compatible'))
          and cells(prop(lamp_gpio, 'reg')) == [0x1800331c, 0x1c, 0x1b00004c, 4]
          and strings(prop('/leds/power', 'default-state')) == ['keep']
          and strings(prop('/leds/power', 'linux,default-trigger')) == ['default-on']
          and 'retain-state-shutdown' in tree.get('/leds/power', {})
          and config.get('LEDS_GPIO') == 'm')
    check('nic_256_entry_ring', cells(prop('/ethernet@18012000', 'realtek,rx-ring-entries')) == [256])
    check('ethtool_uses_physical_ge_port',
          cells(prop('/ethernet@18012000', 'realtek,default-copper-port')) == [1])
    expected = {k: 'y' for k in REQUIRED}
    if optical_module:
        expected.update(LUNA_GPON='m', MODULES='y', MODULE_UNLOAD='n')
    check('required_kernel_features', all(config.get(k, 'n') == v for k, v in expected.items()),
          {k: config.get(k, 'n') for k in expected})
    check('excluded_other_writers_and_bank_overrides', all(config.get(k, 'n') == 'n' for k in FORBIDDEN),
          {k: config.get(k, 'n') for k in FORBIDDEN})
    check('bridge_and_ipv6_available', all(config.get(k) in ('y', 'm') for k in ('BRIDGE', 'IPV6'))
          and (config.get('MODULES') == 'y' or not any(config.get(k) == 'm' for k in ('BRIDGE', 'IPV6'))))
    check('bridge_nft_management_guard_available', config.get('NF_TABLES_BRIDGE') in ('y', 'm'))
    check('kernel_multicast_routing_available',
          all(config.get(k) == 'y' for k in ('IP_MROUTE', 'IPV6_MROUTE')))
    outcomes = overlay_dispatch(overlay_source)
    check('persistent_overlay_dispatch', all(o['pass'] for o in outcomes), outcomes)
    facts['layout'] = strings(prop('/', 'firmware-layout'))
    check('explicit_single_slot_layout', facts['layout'] == [LAYOUT])
    facts['bank_boot_contract'] = {'A': {'bootloader_root': '31:5', 'rootfs_label': 'r0'},
                                   'B': None,
                                   'rootfs_payload_max_bytes': ROOTFS_LIMIT,
                                   'rootfs_descriptor_reserved_bytes': 0,
                                   'uimage_max_bytes': KERNEL_LIMIT}
    facts['optional_size_settings'] = {k: config.get(k, 'n') for k in (
        'HG1_SMALL_KERNEL', 'DEBUG_KERNEL', 'DEBUG_INFO_NONE', 'DEBUG_INFO',
        'BLK_DEV_INITRD', 'COREDUMP', 'ELF_CORE', 'RFKILL', 'LWTUNNEL',
        'RTL9602C_FLOWOFFLOAD', 'GPON_FLOW_OFFLOAD', 'MSDOS_PARTITION',
        'EFI_PARTITION', 'OF_PARTITION', 'BRIDGE', 'IPV6')}
    check('rtl9602c_acceleration_and_diagnostics_compiled', all(config.get(k) == 'y' for k in (
        'RTL9602C_FLOWOFFLOAD', 'GPON_FLOW_OFFLOAD', 'GPON_FLOW_DIAG')))
    return {'schema': 1, 'scope': 'offline_compiled_dtb_and_effective_kernel_config',
            'pass': all(c['pass'] for c in checks), 'checks': checks, 'facts': facts,
            'not_established': ['hardware_boot', 'ethernet_or_pon_runtime',
                                'runtime_ram_margin', 'bank_fit', 'vendor_signature_acceptance',
                                'installed_module_dependency_closure']}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dtb', type=Path, default=KDIR / 'image-rtl9602c_tenda-hg1.dtb')
    parser.add_argument('--kernel-config', type=Path, default=KDIR / 'linux-6.18.63/.config')
    parser.add_argument('--preinit', type=Path, default=PREINIT)
    parser.add_argument('--optical-module', action='store_true')
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    try:
        inputs = {name: path.read_bytes() for name, path in (
            ('dtb', args.dtb), ('kernel_config', args.kernel_config), ('preinit', args.preinit))}
        report = inspect(parse_dtb(inputs['dtb']), parse_config(inputs['kernel_config']),
                         inputs['preinit'].decode('ascii'), args.optical_module)
        report['inputs'] = {name: {'sha256': hashlib.sha256(data).hexdigest(), 'bytes': len(data)}
                            for name, data in inputs.items()}
    except (ValueError, OSError, struct.error) as error:
        report = {'schema': 1, 'pass': False, 'error': str(error)}
    encoded = json.dumps(report, indent=2, sort_keys=True) + '\n'
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(encoded)
    else:
        sys.stdout.write(encoded)
    return 0 if report['pass'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
