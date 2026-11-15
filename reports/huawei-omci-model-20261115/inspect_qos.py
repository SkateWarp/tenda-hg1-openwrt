#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Capture ME 370's UNI QoS request without executing its driver wrapper."""
import argparse
from pathlib import Path
import json
import struct

from unicorn.mips_const import UC_MIPS_REG_RA, UC_MIPS_REG_SP, UC_MIPS_REG_T9, UC_MIPS_REG_V0
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "huawei-mib-20261115"))
from inspect_reset import ResetProbe


class UniQosProbe(ResetProbe):
    MIB350 = 0x350
    PRIORITY_QUEUE = 0x277
    QUEUE_BOUNDARY_SAMPLES = (0, 1, 20, 21, 24, 25, 128, 255)

    def __init__(self, library, mode, mapping, wrapper_result, missing_ability=False):
        self.mode = mode
        self.mapping = mapping
        self.wrapper_result = wrapper_result
        self.inspect_update = False
        self.missing_ability = missing_ability
        self.qos_request = None
        self.queue_reads = []
        self.uni_read = None
        super().__init__(library, feature_enabled=True)

    def intercept(self, cpu, address, size, user_data):
        name = self.imports.get(address)
        if not self.inspect_update or name is None:
            return super().intercept(cpu, address, size, user_data)
        a, b, c, d = [cpu.reg_read(reg) for reg in self.ARGUMENTS]
        result = 0
        if name == 'MIB_Get':
            entity = struct.unpack('>H', cpu.mem_read(b, 2))[0]
            if a == self.table_index:
                assert c == 16 and entity == 0x0101
                row = bytearray(self.saved_row)
                struct.pack_into('>I', row, 4, self.mode)
                cpu.mem_write(b, bytes(row))
            elif a == self.MIB350:
                assert c == 48 and entity == 0 and b == self.temp_row
                row = bytearray(48)
                row[36:42] = bytes(3) + self.mapping.to_bytes(3, 'big')
                cpu.mem_write(b, bytes(row))
            elif a == self.PRIORITY_QUEUE:
                assert c == 48 and 0 <= entity <= 7
                row = bytearray(48)
                struct.pack_into('>H', row, 0, entity)
                struct.pack_into('>I', row, 12, (0x0101 << 16) | (7 - entity))
                row[18] = self.QUEUE_BOUNDARY_SAMPLES[entity]
                cpu.mem_write(b, bytes(row))
                self.queue_reads.append(entity)
            else:
                raise ValueError('Unknown MIB_Get index')
        elif name == 'mib_GetTablePtr':
            assert a == self.MIB350
            result = 0 if self.missing_ability else self.ability_table
        elif name == 'MIB_GetTableEntrySize':
            assert a == self.MIB350
            result = 48
        elif name == 'malloc':
            assert a == 48
            result = self.temp_row
        elif name == 'free':
            assert a == self.temp_row
        elif name == 'MIB_SetAttrToBuf':
            assert a == self.MIB350 and b == 1 and d == self.temp_row
            assert self.read_word(cpu.reg_read(UC_MIPS_REG_SP) + 16) == 2
            assert bytes(cpu.mem_read(c, 2)) == b'\x00\x00'
            cpu.mem_write(d, b'\x00\x00')
        elif name == 'mib_GetAttrPtr':
            assert a == self.MIB350 and b == self.temp_row and c == 16
            result = b + 36
        elif name == 'pptp_eth_uni_me_id_to_switch_port':
            assert a == 0x0101
            self.uni_read = a
            cpu.mem_write(b, b'\x00\x01')
        elif name == 'omci_wrapper_setUniQos':
            assert self.qos_request is None
            port, mapping_enabled, scheduling, *blocks = struct.unpack('>19I', cpu.mem_read(a, 76))
            self.qos_request = {'synthetic_switch_port': port, 'mapping_enabled': mapping_enabled,
                                'scheduling': scheduling, 'priority_to_queue': blocks[:8],
                                'weights': blocks[8:]}
            result = self.wrapper_result
        else:
            return super().intercept(cpu, address, size, user_data)
        cpu.reg_write(UC_MIPS_REG_V0, result & 0xffffffff)

    def update(self):
        reset = self.inspect()
        if not reset["reset_executed"] or reset["class_id"] != 370:
            raise ValueError("Expected the enabled class-370 library")
        self.inspect_update = True
        self.temp_row = self.STACK + 0x1000
        self.ability_table = self.STACK + 0x2000
        self.write_word(self.ability_table + 0x48, self.temp_row)
        self.write_word(self.symbols['MIB_TABLE_ME350_INDEX'], self.MIB350)
        self.write_word(self.symbols['MIB_TABLE_PRIQ_INDEX'], self.PRIORITY_QUEUE)
        self.returned = False
        entry = self.symbols['omci_mib_me_370_oper_update']
        for register in self.ARGUMENTS:
            self.cpu.reg_write(register, 0)
        self.cpu.reg_write(UC_MIPS_REG_SP, self.STACK + 0xff000)
        self.cpu.reg_write(UC_MIPS_REG_T9, entry)
        self.cpu.reg_write(UC_MIPS_REG_RA, self.RETURN)
        self.cpu.emu_start(entry, self.RETURN + 4, timeout=3000000, count=100000)
        assert self.returned
        return reset['sha256'], {'wrapper_request': self.qos_request, 'read_queue_instances': self.queue_reads,
                'pptp_uni': self.uni_read, 'update_result': self.cpu.reg_read(UC_MIPS_REG_V0)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('v21', type=Path)
    parser.add_argument('v26', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    identity = 0x053977
    reverse = sum((7 - i) << (21 - 3 * i) for i in range(8))
    cases = (
        ('reset-mode', 0, identity, 0, False),
        ('enabled-no-ability', 0x03000000, identity, 0, True),
        ('enabled-identity', 0x03000000, identity, 0, False),
        ('enabled-reverse', 0x03000000, reverse, 0, False),
        ('enabled-wrapper-error', 0x03000000, reverse, -5, False),
    )
    records = []
    fingerprints = {}
    for label, mode, mask, wrapper_result, missing in cases:
        results = []
        for version, library in (('V21', args.v21), ('V26', args.v26)):
            sha, result = UniQosProbe(library, mode, mask, wrapper_result, missing).update()
            fingerprints[version] = sha
            results.append(result)
        first, second = results
        assert first == second
        expected = not missing and mode == 0x03000000
        assert bool(first['wrapper_request']) == expected
        if expected:
            request = first['wrapper_request']
            assert request['mapping_enabled'] == (mask != identity)
            queues = list(range(7, -1, -1)) if mask != identity else [0] * 8
            assert request['priority_to_queue'] == queues
            assert request['scheduling'] == 2 and request['synthetic_switch_port'] == 1
            assert request['weights'] == [51, 25, 5, 4, 4, 20, 1, 0]
            assert first['read_queue_instances'] == list(range(8)) and first['pptp_uni'] == 0x0101
        assert first['update_result'] == 0
        records.append({'case': label, 'simulated_wrapper_result': wrapper_result, **first})
    report = {'status': 'PASS', 'firmware_library_sha256': fingerprints,
              'hardware_access': False, 'matching_results': records}
    args.output.write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
