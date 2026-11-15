#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Capture class 350's clock request using synthetic rows and file adapters."""
import argparse
import json
from pathlib import Path
import struct
import sys

from unicorn.mips_const import UC_MIPS_REG_RA, UC_MIPS_REG_SP, UC_MIPS_REG_T9, UC_MIPS_REG_V0

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'huawei-mib-20261115'))
from inspect_reset import ResetProbe


class ClockProbe(ResetProbe):
    def __init__(self, library, attributes, operation, existing, fail_key):
        self.attributes = attributes
        self.operation = operation
        self.existing = existing
        self.fail_key = fail_key
        self.files = []
        self.events = []
        self.read_config = False
        self.in_update = False
        super().__init__(library, feature_enabled=True)

    def stack_arg(self, cpu, index):
        return self.read_word(cpu.reg_read(UC_MIPS_REG_SP) + 16 + index * 4)

    def format_date(self, fmt, values):
        layout = self.string(fmt)
        pattern = '%02u%02u%02u%02u%04u'
        if layout.rstrip('\n') not in (pattern, '=' + pattern, 'DATE=' + pattern):
            raise ValueError(f'Unexpected calendar format {layout!r}')
        return layout % tuple(values)

    def intercept(self, cpu, address, size, data):
        name = self.imports.get(address)
        if not self.in_update or name is None:
            return super().intercept(cpu, address, size, data)
        a, b, c, d = [cpu.reg_read(reg) for reg in self.ARGUMENTS]
        result = 0
        if name == 'MIB_IsInAttrSet':
            assert self.read_word(a) == 0x1357
            result = int(b in self.attributes)
        elif name == 'access':
            assert b == 0
            self.read_config = True
            result = 0 if self.existing else -2
        elif name == 'fopen':
            assert not self.existing
            result = self.file
        elif name == 'fputs':
            assert b == self.file
            self.files.append(self.string(a).strip())
        elif name == 'fprintf':
            assert a == self.file
            values = (c, d, *(self.stack_arg(cpu, i) for i in range(3)))
            self.files.append(self.format_date(b, values).strip())
        elif name == 'fclose':
            assert a == self.file
        elif name == 'snprintf':
            text = self.format_date(c, (d, *(self.stack_arg(cpu, i) for i in range(4))))
            result = len(text)
            if a:
                assert a == self.buffer and b > result
                cpu.mem_write(a, text.encode() + b'\0')
            else:
                assert b == 0
                self.allocation = result + 1
        elif name == 'malloc':
            assert a == self.allocation
            result = self.buffer
        elif name == 'free':
            assert a == self.buffer
        elif name == 'omci_util_ntp_conf_replace_opt_val':
            key, value = self.string(a), self.string(b)
            assert value.startswith('=')
            self.files.append(key + value.rstrip('\n'))
            result = int(key == self.fail_key)
        elif name == 'omci_wrapper_sendOmciEvent':
            self.events.append(list(struct.unpack('>3I', cpu.mem_read(a, 12))))
        else:
            return super().intercept(cpu, address, size, data)
        cpu.reg_write(UC_MIPS_REG_V0, result & 0xffffffff)

    def update(self):
        reset = self.inspect()
        if not reset['reset_executed'] or reset['class_id'] != 350:
            raise ValueError('Expected the enabled class-350 library')
        old, new = self.STACK + 0x1000, self.STACK + 0x2000
        self.buffer, self.file = self.STACK + 0x3000, self.STACK + 0x4000
        self.cpu.mem_write(old, self.saved_row)
        row = bytearray(self.saved_row)
        struct.pack_into('>HBBBBB', row, 0x14, 2026, 11, 15, 12, 34, 56)
        self.cpu.mem_write(new, bytes(row))
        self.in_update = True
        self.returned = False
        entry = self.symbols['HwMe350DrvCfg']
        for register, value in zip(self.ARGUMENTS, (old, new, self.operation, 0x1357)):
            self.cpu.reg_write(register, value)
        self.cpu.reg_write(UC_MIPS_REG_SP, self.STACK + 0xff000)
        self.cpu.reg_write(UC_MIPS_REG_T9, entry)
        self.cpu.reg_write(UC_MIPS_REG_RA, self.RETURN)
        self.cpu.emu_start(entry, self.RETURN + 4, timeout=3000000, count=100000)
        assert self.returned
        return reset['sha256'], {'config_checked': self.read_config, 'setting_requests': self.files,
                                 'event_words': self.events, 'update_result': self.cpu.reg_read(UC_MIPS_REG_V0)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('v21', type=Path)
    parser.add_argument('v26', type=Path)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    calendar = ['ENABLE_NTP_SERVER=0', 'DATE=111512342026']
    notify = [[3, 0, 1]]
    cases = (
        ('date-and-time', {9, 10}, 0, True, '', calendar, notify, 0),
        ('time-only-mask', {10}, 0, True, '', calendar, notify, 0),
        ('unrelated-mask', {8}, 0, True, '', [], [], 0),
        ('other-operation', {9, 10}, 1, True, '', [], [], 0),
        ('create-config', {9, 10}, 0, False, '', calendar, notify, 0),
        ('config-rejected', {9, 10}, 0, True, 'DATE', calendar, [], 1),
    )
    records, fingerprints = [], {}
    for label, attributes, op, exists, fail, settings, events, status in cases:
        observed = []
        for version, library in (('V21', args.v21), ('V26', args.v26)):
            sha, result = ClockProbe(library, attributes, op, exists, fail).update()
            fingerprints[version] = sha
            observed.append(result)
        first, second = observed
        assert first == second == dict(config_checked=bool(settings), setting_requests=settings,
                                       event_words=events, update_result=status), (label, observed)
        records.append({'case': label, 'fake_failed_setting': fail or None, **first})
    report = {'status': 'PASS', 'firmware_library_sha256': fingerprints,
              'hardware_access': False, 'matching_results': records}
    args.output.write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
