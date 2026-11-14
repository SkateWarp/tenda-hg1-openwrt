#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Bounded instruction model for the pinned RTL8290B startup/FSU/DDMI routines.

This is a software oracle, not a CPU or hardware qualification tool. Only the
locked sections can execute. Register accesses, OS services and division are hooks;
there is no host execution of vendor code, network access or device access.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct

from check_watchdog_evidence import fingerprint, read_regular
from isa_audit import executable_sections

ROOT = Path(__file__).resolve().parents[1]
LOCK = ROOT / 'config/rtl8290b-startup-lock.json'


def signed(value, bits=32):
    value &= (1 << bits) - 1
    return value - (1 << bits) if value >> (bits - 1) else value


class StockTrace:
    def __init__(self, lock=None):
        lock = json.loads(LOCK.read_text()) if lock is None else lock
        timing = lock['stock_timing']
        raw_kernel = read_regular(Path(timing['stock']['path']))
        fingerprint(raw_kernel, timing['stock'], 'stock timing kernel')
        if (timing['stock_hz'], timing['stock_tick_microseconds']) != (100, 10000):
            raise ValueError('unreviewed stock tick duration')
        base = int(timing['stock']['base_address'], 0)
        conversions = {
            'jiffies_to_msecs': (0x2402000a, 0x00820018, 0x03e00008, 0x00001012),
            'jiffies_to_usecs': (0x24022710, 0x00820018, 0x03e00008, 0x00001012),
            'msecs_to_jiffies': (0x04810004, 0x24830009, 0x3c023fff, 0x03e00008,
                                 0x3442fffe, 0x2405000a, 0x0065001b, 0x03e00008, 0x00001012)}
        for name, expected in conversions.items():
            spec = timing['functions'][name]
            address, entry, string = (int(spec[k], 0) for k in
                                      ('address', 'export_entry', 'name_address'))
            if (raw_kernel[string - base:string - base + len(name) + 1] != name.encode() + b'\0' or
                    struct.unpack_from('>II', raw_kernel, entry - base) != (address, string)):
                raise ValueError('stock timing export changed')
            raw = raw_kernel[address - base:address - base + spec['size']]
            fingerprint(raw, spec, 'stock timing conversion')
            if (raw != struct.pack('>' + 'I' * len(expected), *expected) or
                    tuple(int(w, 0) for w in spec['words']) != expected):
                raise ValueError('stock timing instructions changed')
        encoding = lock['absr_encoding']
        if (encoding['match'], encoding['mask'], encoding['operands']) != (
                '0x7c00000f', '0xffe007ff', 'd,t'):
            raise ValueError('unreviewed ABSR encoding')
        spec = lock['optical_module']
        self.module = data = read_regular(Path(spec['path']))
        fingerprint(data, spec, 'optical module')
        with Path(spec['path']).open('rb') as stream:
            _, actual = executable_sections(stream.fileno(), len(data))
        actual = {s['name']: s for s in actual}
        wrapper = lock['cold_calibration_wrapper']
        a = actual[wrapper['name']]
        if (a['offset'], a['size']) != (wrapper['offset'], wrapper['size']):
            raise ValueError('cold calibration wrapper section changed')
        raw = data[a['offset']:a['offset'] + a['size']]
        fingerprint(raw, wrapper, 'cold calibration wrapper')
        # Independently checked wrapper: saved register 230, count 20, restoration and
        # bit 1 of 24a; the p[0] branch controls APD after TX/RX initialization.
        for off, expected in {
                0x1c4: (0x02a0f809, 0x24040230, 0x24050080, 0x24040230,
                        0x0220f809, 0x0040a821),
                0x1ec: (0x24040014, 0x24420000, 0x0040f809, 0x27a50018,
                        0x02a02821, 0x0220f809, 0x24040230, 0x24050001,
                        0x8fa20018, 0x24060001, 0x2404024a, 0x0280f809, 0xaec20018),
                0x240: (0x92020578, 0x14400009)}.items():
            if struct.unpack_from('>' + 'I' * len(expected), raw, off) != expected:
                raise ValueError('cold calibration wrapper instructions changed')
        mapping = lock['fsu_parameter_mapping']
        a = actual[mapping['name']]
        if (a['offset'], a['size']) != (mapping['offset'], mapping['size']):
            raise ValueError('FSU parameter mapping section changed')
        raw = data[a['offset']:a['offset'] + a['size']]
        fingerprint(raw, mapping, 'FSU parameter mapping')
        # Independently lock the mode branch and file-to-runtime memcpy setup.
        # Also executable for the post-cold user-parameter initialization trace.
        for off, expected in {
                0x60: (0x3c020000, 0x26050568, 0x24840068, 0x24420000,
                       0x0040f809, 0x24060001),
                0x1d4: (0x2442ffff, 0x304200ff, 0x2c420002, 0x10400008),
                0x1f8: (0x26440028, 0x08000087, 0x26050612),
                0x214: (0x26440028, 0x2605060a, 0x24060004),
                0x250: (0x27a40018, 0x26050616, 0x0260f809, 0x24060002),
                0x274: (0xa6220086, 0x3c020000, 0x92030618, 0x0260f809, 0xa0430000),
                0x2b0: (0x24840038, 0x2605054a, 0x0260f809, 0x24060004)}.items():
            if struct.unpack_from('>' + 'I' * len(expected), raw, off) != expected:
                raise ValueError('FSU/DDMI parameter mapping instructions changed')
        for off, expected in {
                0x26c: (0x2484001c, 0x260505f4),
                0x2d8: (0x24840058, 0x2605055c, 0x0260f809, 0x24060004),
                0x2ec: (0x2484005c, 0x26050560, 0x0260f809, 0x24060004),
                0x3e4: (0x921305e5,), 0x3f8: (0xa2530081,)}.items():
            if struct.unpack_from('>' + 'I' * len(expected), raw, off) != expected:
                raise ValueError('TX power parameter mapping instructions changed')
        for off, expected in {
                0xbc: (0x26840000, 0x0260f809, 0x26050552),
                0xec: (0x24840074, 0x0260f809, 0x2605056c),
                0x110: (0x24840070, 0x0260f809, 0x26050570),
                0x134: (0x24840078, 0x0260f809, 0x26050574),
                0x154: (0x2484007c, 0x260505f0, 0x0260f809, 0x24060004),
                0x174: (0x8e820000, 0x10400011, 0xa2200080, 0x8e22007c,
                        0x1040000b, 0x3c020000, 0x8e220078, 0x10400008,
                        0x3c020000, 0x8e220070, 0x10400005, 0x3c020000,
                        0x8e220074, 0x14400004, 0x24020001, 0x3c020000,
                        0x08000070, 0xa0400080, 0xa2220080),
                0x29c: (0x24840034, 0x26050546, 0x0260f809, 0x24060004),
                0x2c4: (0x2484003c, 0x2605054e, 0x0260f809, 0x24060004),
                0x348: (0x920205df, 0x920305e0, 0x00021200, 0x00431025,
                        0x2c430064, 0x10600003, 0x2403000a, 0x080000dd,
                        0x240203e8, 0x00430018, 0x00001012, 0xa622006a),
                0x37c: (0x920305e1, 0x920405e2, 0x00031a00, 0x00641825,
                        0x2c640064, 0x10800003, 0x24420000, 0x080000eb,
                        0x240303e8, 0x2404000a, 0x00640018, 0x00001812),
                0x400: (0x920205e6, 0x920305e7, 0x00021200, 0x00431025,
                        0x00021400, 0x00021403, 0x00402821, 0x0220f809, 0xa6420082),
                0x428: (0x920205e8, 0x24840000, 0x920305e9, 0x00021200,
                        0x00431025, 0x00021400, 0x00021403)}.items():
            if struct.unpack_from('>' + 'I' * len(expected), raw, off) != expected:
                raise ValueError('RX power parameter mapping instructions changed')
        for key in ('ddmi_gate', 'ddmi_internal_selection', 'tx_prbs_dispatch',
                    'fsu_worker_cadence', 'ddmi_worker_cadence'):
            evidence = lock[key]
            a = actual[evidence['name']]
            if (a['offset'], a['size']) != (evidence['offset'], evidence['size']):
                raise ValueError('DDMI evidence section changed')
            raw = data[a['offset']:a['offset'] + a['size']]
            fingerprint(raw, evidence, key)
            if key == 'ddmi_gate':
                if struct.unpack_from('>7I', raw, 0x18) != (
                        0x24050010, 0x26310000, 0x24040253, 0x0220f809,
                        0x27a60010, 0x97a20010, 0x14400030):
                    raise ValueError('DDMI hardware gate instructions changed')
            elif key == 'ddmi_internal_selection' and (
                  struct.unpack_from('>3I', raw, 0x260) !=
                  (0x24030001, 0x3c020000, 0xa0430000) or
                  struct.unpack_from('>2I', raw, 0x250) != (0x08000099, 0x24030001) or
                  struct.unpack_from('>I', raw, 0x308)[0] != 0x90430605 or
                  struct.unpack_from('>I', raw, 0x324)[0] != 0xa0430000):
                raise ValueError('DDMI internal selection instructions changed')
            if key == 'ddmi_internal_selection':
                for off, expected in {
                        0x29c: (0x2405fffa, 0x920305e4, 0x3c020000, 0x920605dc,
                                0x2464ffff, 0x308400ff, 0xa0450000),
                        0x2bc: (0x2c840064, 0x3c020000, 0x14800004, 0xa0a60000,
                                0x24030064, 0x080000bb, 0xa0430000,
                                0x24040064, 0x0083001a, 0x00002012, 0xa0440000)}.items():
                    if struct.unpack_from('>' + 'I' * len(expected), raw, off) != expected:
                        raise ValueError('post-cold cadence initialization changed')
            if key == 'fsu_worker_cadence' and (
                    struct.unpack_from('>I', raw, 0x4c)[0] != 0x24110064 or
                    struct.unpack_from('>4I', raw, 0x68) !=
                    (0x92c20000, 0x0222001a, 0x0260f809, 0x00002012)):
                raise ValueError('FSU worker cadence instructions changed')
            if key == 'ddmi_worker_cadence' and (
                    struct.unpack_from('>4I', raw, 0x40) !=
                    (0x96240000, 0x0260f809, 0, 0x8f820000) or
                    struct.unpack_from('>3I', raw, 0x50) !=
                    (0xac500000, 0x0240f809, 0x2404012c)):
                raise ValueError('DDMI worker cadence instructions changed')
        loader = lock['refresh_file_loader']
        a = actual[loader['name']]
        if (loader['name'], a['offset'], a['size']) != ('.text.europa_load_config_file', loader['offset'], loader['size']):
            raise ValueError('refresh loader location changed')
        raw = data[a['offset']:a['offset'] + a['size']]
        fingerprint(raw, loader, 'refresh file loader')
        for off, words in {0x20: (0x0240f809, 0x24040390, 0x24040391, 0x0240f809),
                           0x60: (0x34028290, 0x12620004),
                           0x78: (0x0240f809, 0x24040394),
                           0x158: (0x240607d0,), 0x1a0: (0x240607d0,)}.items():
            if struct.unpack_from('>' + 'I' * len(words), raw, off) != words:
                raise ValueError('refresh loader read or buffer contract changed')
        allowed = set()
        for s in spec['sections']:
            a = actual[s['name']]
            if (a['offset'], a['size']) != (s['offset'], s['size']):
                raise ValueError('section location changed: ' + s['name'])
            fingerprint(data[s['offset']:s['offset'] + s['size']], s, s['name'])
            if s['name'] in allowed:
                raise ValueError('duplicate section')
            allowed.add(s['name'])
        if '.text.rtl8290b_config_refresh' not in allowed:
            raise ValueError('refresh executable section missing')
        if not {mapping['name'], '.text._rtl8290b_ddmi_a0_update', '.text.update_ddmi'} <= allowed:
            raise ValueError('post-cold executable sections missing')
        if not {'.text.laser_drv_intrHandle', '.text.laser_drv_intrDisable',
                '.text.laser_drv_intrEnable', '.text.calibration_state_get'} <= allowed:
            raise ValueError('interrupt executable sections missing')
        # Only the B-chip dispatcher is modeled. Lock its halfword identity load
        # and anonymous byte calibration state independently of section hashes.
        irq = actual['.text.laser_drv_intrHandle']
        if (struct.unpack_from('>3I', data, irq['offset'] + 0x190) !=
                (0x3c020000, 0x94460000, 0x14c0000e) or
                struct.unpack_from('>2I', data, irq['offset'] + 0x1d4) !=
                (0x24020001, 0x14c20014)):
            raise ValueError('interrupt chip-selection instructions changed')
        calibration = actual['.text.calibration_state_get']
        if struct.unpack_from('>4I', data, calibration['offset']) != (
                0x3c020000, 0x9042080c, 0x03e00008, 0):
            raise ValueError('interrupt calibration-state instructions changed')

        # The direct path narrows a3 before calling the I2C writer. Model this
        # explicit instruction, not an assumption about hardware truncation.
        direct = actual['.text.rtl8290b_setReg']
        if '.text.rtl8290b_setReg' not in allowed or struct.unpack_from(
                '>I', data, direct['offset'] + 0x258)[0] != 0x324700ff:
            raise ValueError('direct write no longer masks its I2C argument to a byte')
        generic = actual['.text.setReg']
        if '.text.setReg' not in allowed or struct.unpack_from(
                '>I', data, generic['offset'] + 0x23c)[0] != 0x324700ff:
            raise ValueError('generic write no longer masks its I2C argument to a byte')

        shoff = struct.unpack_from('>I', data, 32)[0]
        shsize, shnum, shstr = struct.unpack_from('>HHH', data, 46)
        sections = [struct.unpack_from('>10I', data, shoff + i * shsize)
                    for i in range(shnum)]

        def contents(section):
            return data[section[4]:section[4] + section[5]]

        def name(strings, offset):
            return strings[offset:strings.index(b'\0', offset)].decode('ascii')

        names = contents(sections[shstr])
        section_names = [name(names, s[0]) for s in sections]
        gain = lock['tx_gain_table']
        index = section_names.index('.rodata')
        s = sections[index]
        if ((index, s[4], s[5], gain['size'], gain['entries']) !=
                (gain['section_index'], gain['offset'], gain['section_size'], 1024, 256)):
            raise ValueError('TX gain table layout changed')
        raw = data[s[4]:s[4] + 1024]
        fingerprint(raw, gain, 'TX gain table')
        self.constants = {((index + 1) << 16): raw}
        self.code, self.functions, self.hooks = {}, {}, {}
        self.global_addresses = {}
        for i, s in enumerate(sections):
            if section_names[i] not in allowed:
                continue
            base = (i + 1) << 16
            self.functions[section_names[i].removeprefix('.text.')] = base
            for offset in range(0, s[5], 4):
                self.code[base + offset] = struct.unpack_from('>I', data, s[4] + offset)[0]

        # All assigned section bases are 64-KiB aligned. Reviewed function and
        # constant-symbol addends stay below 0x8000; reject other relocation use.
        for s in sections:
            if s[1] != 9 or section_names[s[7]] not in allowed:
                continue
            symtab = sections[s[6]]
            strings = contents(sections[symtab[6]])
            for offset in range(0, s[5], 8):
                place, info = struct.unpack_from('>II', data, s[4] + offset)
                symbol, kind = info >> 8, info & 255
                n, value, symbol_size, _, _, index = struct.unpack_from(
                    '>IIIBBH', data, symtab[4] + 16 * symbol)
                symbol_name = name(strings, n)
                if not index:
                    external = ('printk', '__udelay', 'osal_sem_mutex_take',
                                'osal_sem_mutex_give', 'schedule_timeout', '__div64_32',
                                'memset', 'memcpy')
                    if symbol_name not in external:
                        raise ValueError('unreviewed external symbol: ' + symbol_name)
                    address = 0x70000000 + 4 * external.index(symbol_name)
                    self.hooks[address] = symbol_name
                else:
                    if value >= 0x8000:
                        raise ValueError('unreviewed symbol addend')
                    address = ((index + 1) << 16) + value
                    if symbol_name in ('rtl8290b_getReg', 'rtl8290b_setReg', 'getReg', 'setReg'):
                        self.hooks[address] = symbol_name
                    if symbol_name in ('rtl8290b_pon_mode', 'fsu_flag', 'workaround_ibim',
                                       'europa_param', 'count_count', 'europa_mutex', 'flash_update',
                                       'internal', 'txsd_mis_patch', 'txsd_fsu_done',
                                       'rxlog_flag', 'rxbound_flag', 'europa_chip_type', 'loopmode'):
                        self.global_addresses[symbol_name] = address
                    if symbol_name == 'loopmode' and (section_names[index], value, symbol_size) != ('.data', 0x380, 1):
                        raise ValueError('refresh loop policy layout changed')
                    if symbol_name == 'europa_load_config_file':
                        if section_names[s[7]] != '.text.rtl8290b_config_refresh':
                            raise ValueError('unreviewed file snapshot caller')
                        self.hooks[address] = 'refresh_file_snapshot'
                    if symbol_name in ('flash_data', 'europa_chip_type'):
                        expected = (56, 2000) if symbol_name == 'flash_data' else (54, 2)
                        if section_names[index] != '.bss' or (value, symbol_size) != expected:
                            raise ValueError('interrupt global layout changed')
                        if symbol_name == 'flash_data':
                            self.flash_address = address
                    if (section_names[s[7]] == '.text.calibration_state_get' and
                            section_names[index] == '.bss' and value == 0):
                        self.global_addresses['calibration_state'] = address + 0x80c
                    if (section_names[s[7]] == '.text.europa_debug_level_set' and
                            section_names[index] == '.data' and value == 0):
                        self.global_addresses['europa_debug_level'] = address + 0x385
                    if (section_names[s[7]] == '.text.update_ddmi' and
                            section_names[index] == '.bss' and value == 0):
                        self.global_addresses['ddmi_phase'] = address + 0x8c0
                pc = ((s[7] + 1) << 16) + place
                word = self.code[pc]
                if kind == 4:  # R_MIPS_26
                    target = address + ((word & 0x3ffffff) << 2)
                    self.code[pc] = (word & 0xfc000000) | (target >> 2)
                elif kind == 5:  # R_MIPS_HI16, reviewed zero high addend
                    if word & 0xffff:
                        raise ValueError('unreviewed high relocation addend')
                    self.code[pc] = (word & 0xffff0000) | ((address + 0x8000) >> 16)
                elif kind == 6:  # R_MIPS_LO16
                    if abs(signed(word, 16) + (address & 0xffff)) >= 0x8000:
                        raise ValueError('unreviewed low relocation addend')
                    self.code[pc] = (word & 0xffff0000) | ((word + address) & 0xffff)
                else:
                    raise ValueError('unreviewed relocation kind')
        self.report = {'module_sha256': hashlib.sha256(data).hexdigest(),
                       'verified_sections': len(allowed),
                       'direct_write_byte_mask_offset': 'rtl8290b_setReg+0x258',
                       'absr_encoding': lock['absr_encoding'],
                       'fsu_parameter_mapping': mapping,
                       'cold_calibration_wrapper': wrapper,
                       'ddmi_gate': lock['ddmi_gate'],
                       'ddmi_internal_selection': lock['ddmi_internal_selection'],
                       'generic_write_byte_mask_offset': 'setReg+0x23c',
                       'tx_gain_table': gain,
                       'tx_prbs_dispatch': lock['tx_prbs_dispatch'],
                       'fsu_worker_cadence': lock['fsu_worker_cadence'],
                       'ddmi_worker_cadence': lock['ddmi_worker_cadence'],
                       'stock_timing': timing,
                       'refresh_file_loader': loader,
                       'refresh_loader_model': 'Complete prevalidated file snapshot; preserves identity reads, no VFS execution or failed/short-file emulation',
                       'scope': 'Bounded software instruction traces; no hardware qualification'}

    def run(self, function, parameters, registers=None, args=None, *, mode=0, reads=None,
            fsu_pending=False, vmpd_value=0, txsd_fsu_seen=False, tx_power_value=0,
            user_parameter_state=None, ddmi_phase=0, calibration_state=0, reload_state=None):
        if ddmi_phase not in (0, 1) or (ddmi_phase and function != 'update_ddmi'):
            raise ValueError('unreviewed DDMI phase')
        if (not 0 <= calibration_state <= 255 or
                (calibration_state and function != 'laser_drv_intrHandle')):
            raise ValueError('unreviewed interrupt calibration state')
        refresh = function == 'rtl8290b_config_refresh'
        if refresh:
            if (reload_state is None or len(reload_state) != 3 or
                    reload_state[0] not in (0, 1) or not 0 <= reload_state[1] <= 255 or
                    reload_state[2] not in (0, 1, 2, 3) or len(parameters) < 1566):
                raise ValueError('unreviewed reload state')
        elif reload_state is not None:
            raise ValueError('unreviewed reload entry')
        self.parameter_base = self.flash_address if refresh else 0x90000000
        self.refresh_loads = []
        self.registers = bytearray(registers if registers is not None else bytes(1024))
        if len(self.registers) != 1024:
            raise ValueError('direct register image must have 1024 bytes')
        self.trace = []
        self.raw_writes = []
        self.delays = []  # (number of prior bus events, microseconds)
        self.scheduler_waits = []  # (number of prior bus events, ticks)
        self.mutex_events = []
        self.mutex_held = False
        self.div64_calls = 0
        self.global_writes = []
        self.reads = {reg: iter(values) for reg, values in (reads or {}).items()}
        if mode not in (0, 1, 2):
            raise ValueError('unreviewed optical mode')
        self.parameters = bytes(parameters)
        self.globals = {a: bytearray({'europa_param': 144, 'count_count': 4,
                                     'europa_mutex': 4, 'rxlog_flag': 2, 'ddmi_phase': 4,
                                     'europa_chip_type': 2}.get(n, 1))
                        for n, a in self.global_addresses.items()}
        self.globals[self.global_addresses['europa_mutex']][:] = (0x60000000).to_bytes(4, 'big')
        # Only file-input startup is in scope; do not execute embedded defaults.
        self.globals[self.global_addresses['flash_update']][0] = 1
        # The reviewed B-chip module initializer selects internal DDMI conversion.
        self.globals[self.global_addresses['internal']][0] = 1
        self.globals[self.global_addresses['europa_chip_type']][:] = b'\x00\x01'
        self.globals[self.global_addresses['calibration_state']][0] = calibration_state
        self.globals[self.global_addresses['ddmi_phase']][:] = ddmi_phase.to_bytes(4, 'big')
        self.globals[self.global_addresses['rtl8290b_pon_mode']][0] = mode
        self.globals[self.global_addresses['fsu_flag']][0] = int(fsu_pending)
        self.globals[self.global_addresses['txsd_fsu_done']][0] = 1 if txsd_fsu_seen else 0xfa
        if user_parameter_state is not None:
            if function != 'rtl8290b_user_parameter_init' or len(user_parameter_state) != 144:
                raise ValueError('unreviewed user-parameter initial state')
            self.globals[self.global_addresses['europa_param']][:] = user_parameter_state
        if len(parameters) >= 1566 and function != 'rtl8290b_user_parameter_init':
            runtime = self.globals[self.global_addresses['europa_param']]
            runtime[0x68] = parameters[1384]
            runtime[0x18:0x1c] = vmpd_value.to_bytes(4, 'big')
            runtime[0x1c:0x20] = parameters[1524:1528]
            runtime[0x58:0x60] = parameters[1372:1380]
            runtime[0x64:0x68] = tx_power_value.to_bytes(4, 'big')
            runtime[0x81] = parameters[1509]
            for target, source in [(0, 1362), (0x34, 1350), (0x3c, 1358),
                                   (0x70, 1392), (0x74, 1388), (0x78, 1396), (0x7c, 1520)]:
                runtime[target:target + 4] = parameters[source:source + 4]
            runtime[0x80] = int(all(int.from_bytes(runtime[o:o + 4], 'big')
                                   for o in (0, 0x70, 0x74, 0x78, 0x7c)))
            for target, source in [(0x6a, 1503), (0x6c, 1505)]:
                value = int.from_bytes(parameters[source:source + 2], 'big')
                runtime[target:target + 2] = ((1000 if value < 100 else value * 10) & 65535).to_bytes(2, 'big')
            runtime[0x82:0x86] = parameters[1510:1514]
            self.globals[self.global_addresses['rxbound_flag']][0] = parameters[1541]
            self.globals[self.global_addresses['txsd_mis_patch']][0] = parameters[1500]
            offset = 1554 if mode else 1546
            runtime[0x28:0x2c] = parameters[offset:offset + 4]
            runtime[0x38:0x3c] = parameters[1354:1358]
            runtime[0x86:0x88] = parameters[1558:1560]
            self.globals[self.global_addresses['workaround_ibim']][0] = parameters[1560]
        if refresh:
            for name, value in zip(('txsd_mis_patch', 'rxbound_flag', 'loopmode'), reload_state):
                self.globals[self.global_addresses[name]][0] = value
        self.stack = bytearray(65536)
        self.r = [0] * 32
        self.hi = self.lo = 0
        self.r[29], self.r[31] = 0x80008000, 0x7fffffff
        # Model only the pinned delay helper's current-task pointer/state.
        self.r[28] = 0x80001000
        self.memory(0x80001000, 4, 0x80001100)
        self.r[4:8] = list(args or (0x90000000, 0, 0, 0))
        pc = self.functions[function]
        for _ in range(3000000):
            if pc == 0x7fffffff:
                if self.mutex_held:
                    raise ValueError('unbalanced stock mutex')
                return signed(self.r[2]), self.trace, bytes(self.registers)
            if pc in self.hooks:
                hook = self.hooks[pc]
                reg, value = self.r[4] & 0xffff, self.r[5] & 0xffff
                if hook == 'printk':
                    self.r[2] = 0
                elif hook == 'refresh_file_snapshot':
                    if not refresh or self.r[31] != self.functions['rtl8290b_config_refresh'] + 0x48 or self.refresh_loads:
                        raise ValueError('unreviewed reload snapshot call')
                    point = len(self.trace)
                    for reg, expected in ((0x390, 0x82), (0x391, 0x90), (0x394, 1)):
                        value = next(self.reads[reg]) if reg in self.reads else self.registers[reg]
                        if value != expected:
                            raise ValueError('unreviewed reload snapshot identity')
                        self.trace.append(('R', reg, value))
                    self.refresh_loads.append((point, len(parameters)))
                    self.r[2] = 1
                elif hook in ('osal_sem_mutex_take', 'osal_sem_mutex_give'):
                    taking = hook == 'osal_sem_mutex_take'
                    if self.r[4] != 0x60000000 or self.mutex_held == taking:
                        raise ValueError('unreviewed mutex operation')
                    if taking and self.r[5] != 0xffffffff:
                        raise ValueError('unreviewed mutex timeout')
                    self.mutex_held = taking
                    self.mutex_events.append((len(self.trace), 'take' if taking else 'give'))
                    self.r[2] = 0
                elif hook == 'schedule_timeout':
                    between_channels = self.r[31] == self.functions['update_ddmi'] + 0x74
                    if (self.r[4] != 1 or self.memory(0x80001100, 4) != 2 or
                            self.mutex_held == between_channels):
                        raise ValueError('unreviewed scheduler wait')
                    self.scheduler_waits.append((len(self.trace), 1))
                    self.memory(0x80001100, 4, 0)
                    self.r[2] = 0
                elif hook == '__div64_32':
                    if not self.r[5]:
                        raise ValueError('division by zero')
                    quotient, remainder = divmod(self.memory(self.r[4], 8), self.r[5])
                    self.memory(self.r[4], 8, quotient)
                    self.r[2] = remainder
                    self.div64_calls += 1
                elif (hook == 'memcpy' and
                      self.functions['rtl8290b_user_parameter_init'] <= self.r[31] <
                      self.functions['rtl8290b_user_parameter_init'] + 0x4a0):
                    self.r[2] = self.user_parameter_memcpy()
                elif hook in ('memset', 'memcpy'):
                    dst, src, size = self.r[4:7]
                    if not 0x80000000 <= dst <= 0x80010000 - size:
                        raise ValueError('unreviewed RX memory destination')
                    if hook == 'memset':
                        sites = {self.functions['rtl8290b_rxPower_get'] + 0xa4: 96,
                                 self.functions['update_ddmi_rx_power'] + 0xc4: 480}
                        if sites.get(self.r[31]) != size or src:
                            raise ValueError('unreviewed RX memset')
                        block = bytes(size)
                    else:
                        sites = [self.functions['_rtl8290b_rxbubble_sort'] + o for o in (0x6c, 0x7c, 0x8c)]
                        if (self.r[31] not in sites or size != 8 or
                                not 0x80000000 <= src <= 0x80010000 - size or
                                max(src, dst) < min(src, dst) + size):
                            raise ValueError('unreviewed RX memcpy')
                        block = bytes(self.memory(src + i, 1) for i in range(size))
                    for i, value in enumerate(block):
                        self.memory(dst + i, 1, value)
                    self.r[2] = dst
                elif hook == '__udelay':
                    if self.r[4] not in (1000, 20000):
                        raise ValueError('unreviewed delay duration')
                    point = len(self.trace)
                    if self.delays and self.delays[-1][0] == point:
                        self.delays[-1] = (point, self.delays[-1][1] + self.r[4])
                    else:
                        self.delays.append((point, self.r[4]))
                else:
                    if reg > 0x3ff:
                        raise ValueError('oracle attempted indirect or aliased access')
                    if hook in ('rtl8290b_getReg', 'getReg'):
                        self.r[2] = (next(self.reads[reg]) if reg in self.reads
                                     else self.registers[reg])
                        if not 0 <= self.r[2] <= 255:
                            raise ValueError('read script value is not a byte')
                        self.trace.append(('R', reg, self.r[2]))
                    else:
                        self.raw_writes.append((reg, value))
                        # Pinned ANDI a3,s2,0xff in the direct transport path.
                        value &= 255
                        self.trace.append(('W', reg, value))
                        self.registers[reg] = value
                        self.r[2] = 0
                pc = self.r[31]
                continue
            branch, target = self.instruction(pc)
            if branch:
                delayed, _ = self.instruction(pc + 4)
                if delayed:
                    raise ValueError('branch in delay slot')
                pc = target
            else:
                pc += 4
        raise ValueError('instruction limit exceeded')

    def user_parameter_memcpy(self):
        """Only the reviewed file-to-runtime copies, including one stack halfword."""
        dst, src, size = self.r[4:7]
        site = self.r[31] - self.functions['rtl8290b_user_parameter_init']
        base = self.global_addresses['europa_param']
        mode = self.memory(self.global_addresses['rtl8290b_pon_mode'], 1)
        copies = {0x78: (0x68, 1384, 1), 0xc8: (0, 1362, 4),
                  0xf8: (0x74, 1388, 4), 0x11c: (0x70, 1392, 4),
                  0x140: (0x78, 1396, 4), 0x164: (0x7c, 1520, 4),
                  0x1f8: (0x24, 1550, 4), 0x214: (0x24, 1542, 4),
                  0x228: (0x28, 1554 if mode else 1546, 4),
                  0x288: (0x1c, 1524, 4), 0x2ac: (0x34, 1350, 4),
                  0x2c0: (0x38, 1354, 4), 0x2d4: (0x3c, 1358, 4),
                  0x2e8: (0x58, 1372, 4), 0x2fc: (0x5c, 1376, 4),
                  0x310: (0x60, 1380, 4)}
        if site == 0x260:
            if (dst, src, size) != (self.r[29] + 24, self.parameter_base + 1558, 2):
                raise ValueError('unreviewed user-parameter stack copy')
        else:
            if site not in copies:
                raise ValueError('unreviewed user-parameter copy site')
            offset, source, length = copies[site]
            if ((dst, src, size) != (base + offset, self.parameter_base + source, length) or
                    (site == 0x1f8 and not mode) or (site == 0x214 and mode)):
                raise ValueError('unreviewed user-parameter copy arguments')
        block = bytes(self.memory(src + i, 1) for i in range(size))
        if site == 0x260:
            self.memory(dst, size, int.from_bytes(block, 'big'))
        else:
            self.globals[base][offset:offset + size] = block
            self.global_writes.append((len(self.trace), dst, size, int.from_bytes(block, 'big')))
        return dst

    def memory(self, address, width, value=None, *, writer_pc=None):
        region = next(((base, buf) for base, buf in self.globals.items()
                       if base <= address and address + width <= base + len(buf)), None)
        if region is not None:
            base, buf = region
            if value is not None:
                site = (writer_pc - self.functions['rtl8290b_user_parameter_init']
                        if writer_pc is not None else None)
                stores = {0x17c: (0x80, 1), 0x1b8: (0x80, 1), 0x1bc: (0x80, 1),
                          0x274: (0x86, 2), 0x334: (0x50, 4), 0x340: (0x54, 4),
                          0x344: (0x48, 4), 0x374: (0x6a, 2), 0x3c4: (0x6c, 2),
                          0x3f8: (0x81, 1), 0x420: (0x82, 2), 0x44c: (0x84, 2)}
                initializing = (
                    (base == self.global_addresses['europa_param'] and
                     stores.get(site) == (address - base, width)) or
                    (site == 0x284 and (address, width) ==
                     (self.global_addresses['workaround_ibim'], 1)) or
                    (site == 0x454 and (address, width) ==
                     (self.global_addresses['rxlog_flag'], 2)))
                cycle_write = (
                    (writer_pc in (self.functions['update_ddmi'] + 0xec,
                                   self.functions['update_ddmi'] + 0xf0) and
                     (address, width) == (self.global_addresses['ddmi_phase'], 4) and
                     value in (0, 1, 2)) or
                    (writer_pc == self.functions['drv_getAsicRegBits'] + 0x50 and
                     self.memory(self.r[29] + 36, 4) == self.functions['update_ddmi'] + 0x48 and
                     (address, width) == (self.global_addresses['rxlog_flag'], 2) and
                     self.r[4] == 0x268 and 0 <= value <= 15))
                mutable = ('fsu_flag', 'count_count', 'txsd_fsu_done', 'europa_debug_level')
                if (not initializing and not cycle_write and
                        base not in (self.global_addresses[n] for n in mutable) and
                        (address, width) not in [(self.global_addresses['europa_param'] + o, 4)
                                                 for o in (0x40, 0x64)]):
                    raise ValueError('optical mode write or other immutable global write')
                self.global_writes.append((len(self.trace), address, width, value))
            offset = address - base
        elif any(base <= address and address + width <= base + len(buf)
                 for base, buf in self.constants.items()):
            if value is not None:
                raise ValueError('immutable gain table write')
            base, buf = next((base, buf) for base, buf in self.constants.items()
                             if base <= address and address + width <= base + len(buf))
            offset = address - base
        elif (self.flash_address <= address and
              address + width <= self.flash_address + min(len(self.parameters), 2000)):
            if value is not None:
                raise ValueError('immutable interrupt file write')
            buf, offset = self.parameters, address - self.flash_address
        elif 0x80000000 <= address and address + width <= 0x80010000:
            buf, offset = self.stack, address - 0x80000000
        elif 0x90000000 <= address and address + width <= 0x90000000 + len(self.parameters):
            if value is not None:
                raise ValueError('parameter write')
            buf, offset = self.parameters, address - 0x90000000
        else:
            raise ValueError('unreviewed memory address: ' + hex(address))
        if address % width:
            raise ValueError('unaligned memory access')
        if value is None:
            return int.from_bytes(buf[offset:offset + width], 'big')
        buf[offset:offset + width] = (value & ((1 << (8 * width)) - 1)).to_bytes(width, 'big')

    def instruction(self, pc):
        if pc not in self.code:
            raise ValueError('execution outside reviewed sections: ' + hex(pc))
        word = self.code[pc]
        op, rs, rt = word >> 26, (word >> 21) & 31, (word >> 16) & 31
        rd, shift, funct = (word >> 11) & 31, (word >> 6) & 31, word & 63
        immediate, imm = word & 65535, signed(word, 16)
        r, branch, target = self.r, False, pc + 8
        if op == 0:
            a, b = r[rs], r[rt]
            if funct == 0: r[rd] = b << shift
            elif funct == 2: r[rd] = b >> shift
            elif funct == 3: r[rd] = signed(b) >> shift
            elif funct == 4: r[rd] = b << (a & 31)
            elif funct == 6: r[rd] = b >> (a & 31)
            elif funct == 7: r[rd] = signed(b) >> (a & 31)
            elif funct in (8, 9):
                branch, target = True, a
                if funct == 9: r[rd] = pc + 8
            elif funct == 10:
                if not b: r[rd] = a
            elif funct == 11:
                if b: r[rd] = a
            elif funct == 16: r[rd] = self.hi
            elif funct == 18: r[rd] = self.lo
            elif funct in (24, 25):
                product = signed(a) * signed(b) if funct == 24 else a * b
                self.hi, self.lo = (product >> 32) & 0xffffffff, product & 0xffffffff
            elif funct in (26, 27):
                if not b: raise ValueError('division by zero')
                if funct == 26:
                    a, b = signed(a), signed(b)
                    q = abs(a) // abs(b)
                    if (a < 0) != (b < 0): q = -q
                    self.lo, self.hi = q & 0xffffffff, (a - q*b) & 0xffffffff
                else:
                    self.lo, self.hi = a // b, a % b
            elif funct == 33: r[rd] = a + b
            elif funct == 35: r[rd] = a - b
            elif funct == 36: r[rd] = a & b
            elif funct == 37: r[rd] = a | b
            elif funct == 38: r[rd] = a ^ b
            elif funct == 39: r[rd] = ~(a | b)
            elif funct == 42: r[rd] = int(signed(a) < signed(b))
            elif funct == 43: r[rd] = int(a < b)
            else: raise ValueError('unreviewed SPECIAL: ' + hex(word))
        elif op == 1 and rt in (0, 1):  # BLTZ / BGEZ
            take = signed(r[rs]) < 0 if rt == 0 else signed(r[rs]) >= 0
            branch = True
            if take: target = pc + 4 + 4 * imm
        elif op in (2, 3):
            branch, target = True, ((pc + 4) & 0xf0000000) | ((word & 0x3ffffff) << 2)
            if op == 3: r[31] = pc + 8
        elif op in (4, 5, 6, 7):
            take = {4: r[rs] == r[rt], 5: r[rs] != r[rt],
                    6: signed(r[rs]) <= 0, 7: signed(r[rs]) > 0}[op]
            branch = True
            if take: target = pc + 4 + 4 * imm
        elif op == 9: r[rt] = r[rs] + imm
        elif op == 10: r[rt] = int(signed(r[rs]) < imm)
        elif op == 11: r[rt] = int(r[rs] < (imm & 0xffffffff))
        elif op == 12: r[rt] = r[rs] & immediate
        elif op == 13: r[rt] = r[rs] | immediate
        elif op == 14: r[rt] = r[rs] ^ immediate
        elif op == 15: r[rt] = immediate << 16
        elif word & 0xffe007ff == 0x7c00000f:
            # Lexra ABSR d,t, independently identified in the opcode patch and
            # LX5280 datasheet pinned by the lock. No saturation for INT_MIN.
            r[rd] = abs(signed(r[rt]))
        elif op in (32, 33, 35, 36, 37):
            r[rt] = self.memory((r[rs] + imm) & 0xffffffff, {32: 1, 33: 2, 35: 4, 36: 1, 37: 2}[op])
            if op in (32, 33):
                r[rt] = signed(r[rt], 8 if op == 32 else 16)
        elif op in (40, 41, 43):
            self.memory((r[rs] + imm) & 0xffffffff, {40: 1, 41: 2, 43: 4}[op], r[rt],
                        writer_pc=pc)
        else: raise ValueError('unreviewed instruction: ' + hex(word))
        self.r = [v & 0xffffffff for v in r]
        self.r[0] = 0
        return branch, target


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--lock', type=Path, default=LOCK)
    args = parser.parse_args()
    print(json.dumps(StockTrace(json.loads(args.lock.read_text())).report, indent=2))
