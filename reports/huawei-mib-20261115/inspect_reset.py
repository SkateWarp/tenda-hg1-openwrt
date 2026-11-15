#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Record Huawei managed-entity reset calls from a local Tenda firmware library."""
import argparse
import json
from pathlib import Path
import struct
import sys

from unicorn.mips_const import UC_MIPS_REG_RA, UC_MIPS_REG_SP, UC_MIPS_REG_T9, UC_MIPS_REG_V0

TOOLS = Path(__file__).resolve().parents[2] / 'overlay/tools/tenda-hg1'
sys.path.insert(0, str(TOOLS))
from vendor_mib_probe import InitializerProbe


class ResetProbe(InitializerProbe):
    RESET_IMPORTS = {'MIB_Default', 'MIB_Set', 'omci_GetOltAccAttrSet', 'OMCI_MeOperCfg', 'remove'}
    ACCESS_MARKER = 0xffff

    def __init__(self, library, feature_enabled):
        self.default_row = None
        self.saved_row = None
        self.reset_calls = []
        super().__init__(library, feature_enabled)

    def intercept(self, cpu, address, size, user_data):
        name = self.imports.get(address)
        if self.default_row is None or name not in self.RESET_IMPORTS:
            return super().intercept(cpu, address, size, user_data)
        table, second, third, fourth = [cpu.reg_read(reg) for reg in self.ARGUMENTS]
        self.reset_calls.append(name)
        result = 0
        if name == 'remove':
            self.string(table)
        elif table != self.table_index:
            raise ValueError('Reset referenced another MIB table')
        elif name in ('MIB_Default', 'MIB_Set'):
            if not second or third != len(self.default_row):
                raise ValueError('Unexpected reset row buffer or length')
            if name == 'MIB_Default':
                cpu.mem_write(second, self.default_row)
            else:
                if self.saved_row is not None:
                    raise ValueError('Reset attempted to save a second row')
                self.saved_row = bytes(cpu.mem_read(second, third))
        elif name == 'omci_GetOltAccAttrSet':
            if second != 4:
                raise ValueError('Unexpected attribute access query')
            result = self.ACCESS_MARKER
        elif name == 'OMCI_MeOperCfg':
            stack = cpu.reg_read(UC_MIPS_REG_SP)
            if (second != 0 or fourth != 4 or
                    self.read_word(stack + 16) != self.ACCESS_MARKER or
                    self.read_word(stack + 20) != 0 or self.saved_row is None or
                    bytes(cpu.mem_read(third, len(self.saved_row))) != self.saved_row):
                raise ValueError('Unexpected reset configuration call')
        cpu.reg_write(UC_MIPS_REG_V0, result)

    def inspect(self):
        initialized = super().inspect()
        report = {
            'library': initialized['library'], 'sha256': initialized['sha256'],
            'feature_0x14_enabled': self.feature_enabled,
            'initializer_result': initialized['initializer_result'],
            'reset_executed': False, 'hardware_access': False,
        }
        if 'table' not in initialized:
            return report

        layout = initialized['table']
        class_id = layout['class_id']
        if class_id not in (350, 370, 373):
            raise ValueError('Unsupported Huawei class')
        self.table_index, table, operations = self.registrations[0]
        entry = self.symbols[f'omci_mib_me_{class_id}_oper_reset']
        default_address = self.read_word(table + 36)
        if (default_address != self.symbols[f'gMibMe{class_id}DefRow'] or
                self.read_word(operations + 36) != entry):
            raise ValueError('Unexpected reset registration')
        self.default_row = bytes(self.cpu.mem_read(default_address, layout['row_bytes']))
        self.write_word(self.symbols['gUsrLogLevel'], 0)
        self.returned = False
        for register in self.ARGUMENTS:
            self.cpu.reg_write(register, 0)
        self.cpu.reg_write(UC_MIPS_REG_SP, self.STACK + 0xff000)
        self.cpu.reg_write(UC_MIPS_REG_T9, entry)
        self.cpu.reg_write(UC_MIPS_REG_RA, self.RETURN)
        self.cpu.emu_start(entry, self.RETURN + 4, timeout=3000000, count=100000)
        if not self.returned or self.cpu.reg_read(UC_MIPS_REG_V0) or self.saved_row is None:
            raise RuntimeError('Reset did not finish with a saved row')

        names = {address: name for name, address in self.symbols.items()}
        callbacks = {}
        for offset in range(0, 68, 4):
            target = self.read_word(operations + offset)
            if target:
                callbacks[offset] = names.get(target, hex(target - self.BASE))
        report.update(reset_executed=True, class_id=class_id,
                      instance=struct.unpack_from('>H', self.saved_row)[0],
                      row_bytes=len(self.saved_row), recorded_reset_calls=self.reset_calls,
                      operation_bitmap=layout['operations_mask'], registered_callbacks=callbacks)
        if class_id == 373:
            parts = []
            for index in range(15):
                start = 3 + index * 26
                parts.append(self.saved_row[start:start + 25].rstrip(b'\0'))
            report['parts'] = self.saved_row[2]
            report['part_lengths'] = list(map(len, parts))
            report['reference_huawei_model_present'] = b'EchoLife HG8010H' in b''.join(parts)
        return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path)
    parser.add_argument('--feature-disabled', action='store_true')
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    result = ResetProbe(args.library, not args.feature_disabled).inspect()
    args.output.write_text(json.dumps(result, indent=2) + '\n')


if __name__ == '__main__':
    main()
