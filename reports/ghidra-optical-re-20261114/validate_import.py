#!/usr/bin/env python3
"""Compare a private Ghidra import with ELF bytes and MIPS REL arithmetic."""
import csv
import hashlib
import json
from collections import Counter, defaultdict
from pathlib import Path
from elftools.elf.elffile import ELFFile
from elftools.elf.relocation import RelocationSection

ROOT = Path(__file__).resolve().parent
def table(path):
    return list(csv.DictReader(path.open(), delimiter='\t'))

def signed16(x):
    x &= 0xffff
    return x if x < 0x8000 else x - 0x10000

def main():
    block_rows = table(ROOT / 'memory-v1/blocks.tsv')
    blocks = {}
    for b in block_rows:
        if b['name'] in blocks:
            raise ValueError('Ambiguous block name: ' + b['name'])
        blocks[b['name']] = b
    imported_symbols = defaultdict(list)
    for s in table(ROOT / 'memory-v1/symbols.tsv'):
        if s['external'] == 'false' and not ':' in s['address']:
            imported_symbols[s['name']].append(int(s['address'], 16))
    errors, checked, untouched, deferred = [], Counter(), 0, 0
    raw = (ROOT / 'inputs/europa_drv.ko').read_bytes()
    with (ROOT / 'inputs/europa_drv.ko').open('rb') as f:
        elf = ELFFile(f)
        sections = list(elf.iter_sections())
        originals, imported, starts = {}, {}, {}
        for index, section in enumerate(sections):
            if section.name not in blocks or section['sh_type'] == 'SHT_NOBITS' or not section['sh_flags'] & 2:
                continue
            b = blocks[section.name]
            if b['initialized'] != 'true':
                continue
            data = (ROOT / 'memory-v1' / (b['index'] + '.bin')).read_bytes()
            if len(data) != section['sh_size']:
                errors.append(dict(section=section.name, error='block size mismatch'))
                continue
            originals[index] = section.data()
            imported[index] = data
            starts[index] = int(b['start'], 16)

        def address(symbol):
            index = symbol['st_shndx']
            if index == 'SHN_UNDEF':
                matches = imported_symbols[symbol.name]
                if len(matches) != 1:
                    raise ValueError('Ambiguous undefined symbol: ' + symbol.name)
                return matches[0]
            if index == 'SHN_ABS':
                return symbol['st_value']
            b = blocks[sections[index].name]
            return int(b['start'], 16) + symbol['st_value']

        expected = {i: bytearray(data) for i, data in originals.items()}
        relocation_bytes = defaultdict(set)
        for section in sections:
            if not isinstance(section, RelocationSection):
                continue
            index = section['sh_info']
            if index not in imported:
                continue
            symbols = sections[section['sh_link']]
            pending = defaultdict(list)
            for relocation in section.iter_relocations():
                off, kind, symidx = relocation['r_offset'], relocation['r_info_type'], relocation['r_info_sym']
                symbol = symbols.get_symbol(symidx)
                s = address(symbol)
                original = int.from_bytes(originals[index][off:off+4], 'big')
                relocation_bytes[index].update(range(off, off+4))
                checked[str(kind)] += 1
                if kind == 5:
                    pending[symidx].append((off, original))
                    deferred += 1
                    continue
                if kind == 6:
                    lo = signed16(original)
                    for hi_off, hi in pending.pop(symidx, []):
                        value = (s + ((hi & 0xffff) << 16) + lo + 0x8000) >> 16
                        value = (hi & 0xffff0000) | (value & 0xffff)
                        expected[index][hi_off:hi_off+4] = value.to_bytes(4, 'big')
                    value = (original & 0xffff0000) | ((s + lo) & 0xffff)
                elif kind == 2:
                    value = (s + original) & 0xffffffff
                elif kind == 4:
                    addend = (original & 0x03ffffff) << 2
                    if symbol['st_info']['bind'] != 'STB_LOCAL' and symbol['st_info']['type'] != 'STT_SECTION' and addend & 0x08000000:
                        addend -= 0x10000000
                    value = (original & 0xfc000000) | (((s + addend) >> 2) & 0x03ffffff)
                else:
                    raise ValueError('Unsupported relocation type ' + str(kind))
                expected[index][off:off+4] = value.to_bytes(4, 'big')
            if pending:
                errors.append(dict(section=section.name, error='Unpaired HI16', count=sum(map(len,pending.values()))))
        for index, data in imported.items():
            untouched += len(data) - len(relocation_bytes[index])
            for off in range(0, len(data), 4):
                if data[off:off+4] != expected[index][off:off+4]:
                    errors.append(dict(section=sections[index].name, offset=hex(off),
                                       analysis_address=hex(starts[index]+off),
                                       error='Imported bytes differ from expected REL result'))
        selected = []
        functions = {x['name']:x for x in table(ROOT/'exports-v1/functions.tsv')}
        selections = [(directory, row) for directory in ['exports-v1', 'exports-v2']
                      for row in table(ROOT/directory/'selected.tsv')]
        for directory, row in selections:
            name = row['name']
            fn = functions[name]
            sec = next(s for s in sections if s.name==fn['block'])
            asm = table(ROOT/directory/(name+'.asm.tsv'))
            selected.append(dict(name=name, section=sec.name, elf_section_bytes=sec['sh_size'],
                                 ghidra_body_bytes=int(fn['body_bytes']),
                                 exported_instruction_bytes=sum(len(x['relocated_bytes'])//2 for x in asm),
                                 completed=row['completed']=='true'))
        report = dict(module_sha256=hashlib.sha256(raw).hexdigest(),
                      checked_initialized_sections=len(imported),
                      checked_relocations=dict(checked),
                      deferred_hi16_matched=deferred,
                      non_relocated_bytes_compared=untouched,
                      mismatch_count=len(errors), first_mismatches=errors[:20],
                      selected=selected,
                      limitations='Validates imported bytes and relocation arithmetic, not decompiler types, control flow, RLX instruction semantics, GPIO meaning or runtime behavior. Analysis addresses are not runtime addresses.')
        (ROOT/'import-validation-v1.json').write_text(json.dumps(report,indent=2)+'\n')
        print(json.dumps({k:v for k,v in report.items() if k!='selected'},indent=2))
        print('selected function coverage',len(selected), 'incomplete byte coverage', [x for x in selected if x['exported_instruction_bytes']!=x['elf_section_bytes']])
        return bool(errors)

if __name__ == '__main__':
    raise SystemExit(main())
