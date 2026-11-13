#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Inspect a Realtek vendor MIB initializer in isolated MIPS memory.

Requires pyelftools and Unicorn. Supply a local MIPS32 big-endian ELF library;
no vendor binary is downloaded or included. Only mibTable_init is executed.
The explicit adapters record SDK registration calls and implement memory
copies, but do not emulate a MIB database, OMCI transport or hardware.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct

from elftools.elf.elffile import ELFFile
from elftools.elf.relocation import RelocationSection
from unicorn import Uc, UC_ARCH_MIPS, UC_MODE_MIPS32, UC_MODE_BIG_ENDIAN, UC_HOOK_CODE
from unicorn.mips_const import (UC_MIPS_REG_A0, UC_MIPS_REG_A1, UC_MIPS_REG_A2,
                                UC_MIPS_REG_A3, UC_MIPS_REG_SP, UC_MIPS_REG_T9,
                                UC_MIPS_REG_RA, UC_MIPS_REG_V0)


class InitializerProbe:
    BASE = 0x10000000
    IMAGE_SIZE = 0x200000
    STACK = 0x20000000
    IMPORTS = 0x30000000
    RETURN = 0x40000000
    ARGUMENTS = (UC_MIPS_REG_A0, UC_MIPS_REG_A1, UC_MIPS_REG_A2, UC_MIPS_REG_A3)

    def __init__(self, library, feature_enabled):
        self.library = library
        self.feature_enabled = feature_enabled
        self.calls = []
        self.registrations = []
        self.imports = {}
        self.symbols = {}
        self.returned = False
        self.cpu = Uc(UC_ARCH_MIPS, UC_MODE_MIPS32 | UC_MODE_BIG_ENDIAN)
        for base, size in ((self.BASE, self.IMAGE_SIZE), (self.STACK, 0x100000),
                           (self.IMPORTS, 0x100000), (self.RETURN, 0x1000)):
            self.cpu.mem_map(base, size)
        with library.open('rb') as stream:
            self.load(ELFFile(stream))
        self.cpu.hook_add(UC_HOOK_CODE, self.intercept)

    def read_word(self, address):
        return struct.unpack('>I', self.cpu.mem_read(address, 4))[0]

    def write_word(self, address, value):
        self.cpu.mem_write(address, struct.pack('>I', value & 0xffffffff))

    def load(self, elf):
        if (elf.elfclass != 32 or elf.little_endian or
                elf['e_machine'] != 'EM_MIPS' or elf['e_type'] != 'ET_DYN'):
            raise ValueError('Expected a MIPS32 big-endian shared library')
        for segment in elf.iter_segments():
            if segment['p_type'] != 'PT_LOAD':
                continue
            if segment['p_vaddr'] + segment['p_memsz'] > self.IMAGE_SIZE:
                raise ValueError('ELF segment exceeds the private image mapping')
            self.cpu.mem_write(self.BASE + segment['p_vaddr'], segment.data())

        symbols = list(elf.get_section_by_name('.dynsym').iter_symbols())
        for symbol in symbols:
            if not symbol.name:
                continue
            if symbol['st_shndx'] != 'SHN_UNDEF':
                address = self.BASE + symbol['st_value']
            else:
                address = self.IMPORTS + len(self.imports) * 0x20
                self.imports[address] = symbol.name
                if symbol['st_info']['type'] == 'STT_OBJECT':
                    if symbol['st_size'] > 0x20:
                        raise ValueError('Imported object exceeds its adapter slot')
                    self.cpu.mem_write(address, bytes(0x20))
                else:
                    # jr ra; nop. The callback supplies the return value.
                    self.cpu.mem_write(address, struct.pack('>II', 0x03e00008, 0))
            self.symbols[symbol.name] = address

        dynamic = {tag.entry.d_tag: tag.entry
                   for tag in elf.get_section_by_name('.dynamic').iter_tags()}
        got = self.BASE + dynamic['DT_PLTGOT'].d_ptr
        local_count = dynamic['DT_MIPS_LOCAL_GOTNO'].d_val
        first_global = dynamic['DT_MIPS_GOTSYM'].d_val
        for index in range(2, local_count):
            address = got + 4 * index
            # Zero is also a relocatable local base, not a null pointer.
            self.write_word(address, self.read_word(address) + self.BASE)
        for index, symbol in enumerate(symbols[first_global:]):
            self.write_word(got + 4 * (local_count + index),
                            self.symbols.get(symbol.name, 0))
        for section in elf.iter_sections():
            if not isinstance(section, RelocationSection):
                continue
            for relocation in section.iter_relocations():
                if not relocation['r_offset']:
                    continue
                if relocation['r_info_type'] != 3:  # R_MIPS_REL32
                    raise ValueError('Unsupported ELF relocation')
                address = self.BASE + relocation['r_offset']
                symbol = symbols[relocation['r_info_sym']]
                base = self.symbols[symbol.name] if symbol.name else self.BASE
                self.write_word(address, self.read_word(address) + base)

    def intercept(self, cpu, address, size, user_data):
        if address == self.RETURN:
            self.returned = True
            cpu.emu_stop()
            return
        name = self.imports.get(address)
        if name is None:
            return
        args = [cpu.reg_read(register) for register in self.ARGUMENTS]
        self.calls.append({'name': name, 'arguments': args})
        result = 0
        if name == 'feature_api_is_registered':
            if args[0] != 0x14:
                raise ValueError('Initializer queried an unexpected feature')
            result = 0 if self.feature_enabled else 0x105
        elif name == 'memset':
            if args[2] > self.IMAGE_SIZE:
                raise ValueError('Memory adapter length exceeds the inspection limit')
            cpu.mem_write(args[0], bytes([args[1] & 255]) * args[2])
            result = args[0]
        elif name in ('memcpy', 'memmove'):
            if args[2] > self.IMAGE_SIZE:
                raise ValueError('Memory adapter length exceeds the inspection limit')
            cpu.mem_write(args[0], bytes(cpu.mem_read(args[1], args[2])))
            result = args[0]
        elif name == 'MIB_InfoRegister':
            self.registrations.append(args[:3])
        elif name == 'MIB_RegisterCallback':
            if args[1:3] != [0, 0]:
                raise ValueError('A non-null registration callback needs an adapter')
        elif name == 'MIB_Proprietary_Reg':
            pass  # Record the group; no database implementation is assumed.
        else:
            raise ValueError('Unhandled SDK import: ' + name)
        cpu.reg_write(UC_MIPS_REG_V0, result)

    def string(self, address):
        if not address:
            return ''
        raw = bytes(self.cpu.mem_read(address, 256))
        if b'\0' not in raw:
            raise ValueError('Unterminated metadata string')
        return raw.split(b'\0', 1)[0].decode('ascii')

    def inspect(self):
        entry = self.symbols['mibTable_init']
        for register, value in zip(self.ARGUMENTS, (170, 0, 0, 0)):
            self.cpu.reg_write(register, value)
        self.cpu.reg_write(UC_MIPS_REG_SP, self.STACK + 0xff000)
        self.cpu.reg_write(UC_MIPS_REG_T9, entry)
        self.cpu.reg_write(UC_MIPS_REG_RA, self.RETURN)
        self.cpu.emu_start(entry, self.RETURN + 4, timeout=3000000, count=100000)
        if not self.returned:
            raise RuntimeError('Initializer did not return within the execution budget')
        report = {
            'schema': 1, 'library': self.library.name,
            'sha256': hashlib.sha256(self.library.read_bytes()).hexdigest(),
            'feature_0x14_enabled': self.feature_enabled,
            'initializer_result': self.cpu.reg_read(UC_MIPS_REG_V0),
            'calls': self.calls, 'hardware_access': False,
            'scope': 'Isolated initializer and explicit SDK registration adapters only'
        }
        if not self.registrations:
            return report
        if len(self.registrations) != 1:
            raise ValueError('Expected one registered MIB table')
        _, address, _ = self.registrations[0]
        table = struct.unpack('>11I', self.cpu.mem_read(address, 44))
        if not 1 <= table[7] <= 17 or not 2 <= table[8] <= 4096:
            raise ValueError('Unexpected MIB table dimensions')
        attributes = []
        for index in range(table[7]):
            attr = struct.unpack('>10I', self.cpu.mem_read(table[10] + index * 40, 40))
            attributes.append({
                'index': index, 'name': self.string(attr[0]),
                'description': self.string(attr[1]), 'type': attr[2],
                'declared_width': attr[3], 'metadata_words': list(attr[4:])
            })
        report['table'] = {
            'class_id': table[3], 'name': self.string(table[0]),
            'row_bytes': table[8], 'max_rows': table[5],
            'operations_mask': table[6], 'attributes': attributes
        }
        return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path)
    parser.add_argument('--feature-disabled', action='store_true')
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    result = InitializerProbe(args.library, not args.feature_disabled).inspect()
    args.output.write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps({'library': result['library'],
                      'initializer_result': result['initializer_result'],
                      'registered': 'table' in result}))
