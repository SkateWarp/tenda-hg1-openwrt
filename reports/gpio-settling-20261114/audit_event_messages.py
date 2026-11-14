#!/usr/bin/env python3
"""Read the pinned optical module's event messages; requires pyelftools 0.32."""
import argparse
import hashlib
import json
from pathlib import Path
import struct

from elftools.elf.elffile import ELFFile

MODULE_SHA256 = '42c4bc1e8fa793d7c3091c565110f6646606adee4cc1cebabe270287c126975b'
# Register, source register number, ANDI offset, mask, message HI16 relocation.
CASES = (
    (0x384, 19, 0x74, 0x80, 0x80),
    (0x384, 19, 0x94, 0x40, 0xa0),
    (0x384, 19, 0xb4, 0x20, 0xc0),
    (0x384, 19, 0xe4, 0x10, 0xf0),
    (0x384, 19, 0x104, 0x08, 0x110),
    (0x384, 19, 0x124, 0x04, 0x130),
    (0x384, 19, 0x144, 0x02, 0x150),
    (0x385, 16, 0x248, 0x20, 0x254),
    (0x385, 16, 0x268, 0x10, 0x274),
    (0x385, 16, 0x288, 0x08, 0x294),
    (0x385, 16, 0x2a8, 0x04, 0x2b4),
    (0x385, 16, 0x2c8, 0x02, 0x2d0),
    (0x385, 16, 0x2e4, 0x01, 0x2f0),
)


def audit(path):
    assert hashlib.sha256(path.read_bytes()).hexdigest() == MODULE_SHA256
    with path.open('rb') as stream:
        elf = ELFFile(stream)
        assert elf.elfclass == 32 and not elf.little_endian
        assert elf['e_machine'] == 'EM_MIPS'
        section = elf.get_section_by_name('.text.laser_drv_intrHandle')
        code = section.data()
        relsecs = [s for s in elf.iter_sections() if s['sh_type'] == 'SHT_REL' and
                   elf.get_section(s['sh_info']).name == section.name]
        assert len(relsecs) == 1
        relsec = relsecs[0]
        symbols = elf.get_section(relsec['sh_link'])
        relocations = {r['r_offset']: r for r in relsec.iter_relocations()}
        rows = []
        for register, source, offset, mask, message_offset in CASES:
            word = struct.unpack_from('>I', code, offset)[0]
            assert word >> 26 == 0x0c and (word >> 21) & 31 == source
            assert word & 0xffff == mask
            relocation = relocations[message_offset]
            assert relocation['r_info_type'] == 5  # R_MIPS_HI16
            # Local $LC names repeat across input objects. Resolve the actual
            # relocation's symbol index, never a dictionary keyed by its name.
            symbol = symbols.get_symbol(relocation['r_info_sym'])
            strings = elf.get_section(symbol['st_shndx'])
            start = symbol['st_value'] - strings['sh_addr']
            text = strings.data()[start:].split(b'\0', 1)[0].decode('ascii')
            assert text.startswith('<0>') and text.endswith('\n')
            rows.append(dict(register=hex(register), mask=hex(mask),
                             instruction_offset=hex(offset), instruction='%08x' % word,
                             message_relocation_offset=hex(message_offset),
                             symbol_index=relocation['r_info_sym'], message=text.strip()))
    return dict(status='PASS_PINNED_EVENT_MESSAGE_AUDIT', module_sha256=MODULE_SHA256,
                section='.text.laser_drv_intrHandle',
                section_sha256=hashlib.sha256(code).hexdigest(), events=rows,
                scope='Selected instruction masks and their original diagnostic strings. '
                      'Labels do not establish board wiring, electrical polarity, '
                      'fault causation or permission to bypass activation checks.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--module', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    report = audit(args.module)
    with args.output.open('x') as stream:
        json.dump(report, stream, indent=2)
        stream.write('\n')
    print(report['status'])
