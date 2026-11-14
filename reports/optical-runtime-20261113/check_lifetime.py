#!/usr/bin/env python3
"""Compare two built kernels and their Luna objects (requires pyelftools 0.32)."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

from elftools.elf.elffile import ELFFile

TABLES = ('sds_analog_golden', 'fib_reg0_banks')


def inspect(path, linked):
    with path.open('rb') as stream:
        elf = ELFFile(stream)
        assert elf.elfclass == 32 and not elf.little_endian
        assert elf['e_machine'] == 'EM_MIPS'
        symbols = {s.name: s for s in elf.get_section_by_name('.symtab').iter_symbols()}
        result = {'sha256': hashlib.sha256(path.read_bytes()).hexdigest(), 'tables': {}}
        if linked:
            begin, end = [symbols[n]['st_value'] for n in ('__init_begin', '__init_end')]
            result.update(init_begin=hex(begin), init_end=hex(end))
        blobs = {}
        for name in TABLES:
            symbol = symbols[name]
            section = elf.get_section(symbol['st_shndx'])
            address, size = symbol['st_value'], symbol['st_size']
            offset = address - section['sh_addr']
            data = section.data()[offset:offset + size]
            assert len(data) == size and size > 0
            blobs[name] = data
            item = dict(address=hex(address), bytes=size, section=section.name,
                        section_writable=bool(section['sh_flags'] & 1),
                        allocated=bool(section['sh_flags'] & 2),
                        sha256=hashlib.sha256(data).hexdigest())
            if linked:
                item.update(inside_init_memory=begin <= address and address + size <= end,
                            overlaps_init_memory=address < end and address + size > begin)
            result['tables'][name] = item
        result['runtime_function_section'] = elf.get_section(
            symbols['gpon_serdes_init']['st_shndx']).name
        return result, blobs


def modpost(tool, obj, output):
    output.mkdir()
    shutil.copyfile(obj, output / 'vmlinux.o')
    run = subprocess.run([str(tool), '-E', '-w', '-o', 'Module.symvers', 'vmlinux.o'],
                         cwd=output, text=True, capture_output=True)
    log = run.stdout + run.stderr
    (output / 'output.log').write_text(log)
    return dict(returncode=run.returncode,
                section_mismatches=log.count('section mismatch in reference'),
                fatal='ERROR: modpost: Section mismatches detected.' in log)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('before_elf', 'before_object', 'after_elf', 'after_object',
                 'modpost', 'kernel_config', 'output'):
        parser.add_argument('--' + name.replace('_', '-'), required=True, type=Path)
    args = parser.parse_args()
    args.output.mkdir(exist_ok=False)
    before, before_bytes = inspect(args.before_elf, True)
    after, after_bytes = inspect(args.after_elf, True)
    obj, obj_bytes = inspect(args.after_object, False)
    assert before_bytes == after_bytes == obj_bytes
    for name in TABLES:
        assert before['tables'][name]['inside_init_memory']
        assert not after['tables'][name]['overlaps_init_memory']
        assert after['tables'][name]['allocated']
        assert after['tables'][name]['section'] == '.rodata'
        assert obj['tables'][name]['allocated'] and not obj['tables'][name]['section_writable']
    assert after['runtime_function_section'] == '.text'
    old_check = modpost(args.modpost.resolve(), args.before_object, args.output / 'before')
    new_check = modpost(args.modpost.resolve(), args.after_object, args.output / 'after')
    assert old_check == dict(returncode=1, section_mismatches=4, fatal=True)
    assert new_check == dict(returncode=0, section_mismatches=0, fatal=False)
    assert '# CONFIG_SECTION_MISMATCH_WARN_ONLY is not set' in args.kernel_config.read_text()
    report = dict(status='PASS', before=before, after=after, corrected_object=obj,
                  table_bytes_identical=True,
                  retained_table_bytes=sum(len(data) for data in after_bytes.values()),
                  predecessor_modpost=old_check, corrected_modpost=new_check,
                  effective_section_mismatches_are_fatal=True,
                  hardware_reinitialization_exercised=False,
                  scope='Actual MIPS object relocations and linked ELF lifetime. '
                        'No runtime memory protection or optical hardware qualification.')
    (args.output / 'lifetime-check.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
