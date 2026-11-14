#!/usr/bin/env python3
"""Check the stock HG1 autoDisTx wrapper, callers, and startup scope offline."""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import struct

from elftools.elf.dynamic import DynamicSegment
from elftools.elf.elffile import ELFFile


BASE = 0x80000000
KERNEL_SHA256 = '0a6653e78b44c12aa42c1e050b2444f390b8d1d9adeda81a576d2421f23e011d'
LIBRARY_SHA256 = 'bfe4c06932d468bdf24b939a38a2ae8560ec867abb97597d9d963664ec6605c1'
SYMBOLS = {'rtk_gpon_autoDisTx_set', 'dal_rtl9602c_gpon_autoDisTx_set'}
BOOT_PROGRAMS = {'bin/checkomci', 'bin/initRGapi', 'bin/diag',
                 'bin/omci_app', 'bin/pondetect', 'bin/europacli'}


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def span(data, offset, size):
    if offset < 0 or offset + size > len(data):
        raise ValueError('Span outside the pinned input')
    return data[offset:offset + size]


def word(data, offset):
    return struct.unpack('>I', span(data, offset, 4))[0]


def s16(number):
    number &= 0xffff
    return number - 0x10000 if number & 0x8000 else number


def target(pc, instruction):
    return ((pc + 4) & 0xf0000000) | ((instruction & 0x03ffffff) << 2)


def kernel_calls(raw, destinations):
    calls = {address: [] for address in destinations}
    for offset in range(0, len(raw) - 3, 4):
        instruction, = struct.unpack_from('>I', raw, offset)
        if instruction >> 26 not in (2, 3):
            continue
        pc = BASE + offset
        destination = target(pc, instruction)
        if destination in calls:
            calls[destination].append(hex(pc))
    return {hex(address): sites for address, sites in calls.items()}


def kernel_fields(raw, register, wanted):
    entry = 0x8090caa0 + 24 * register
    offset, count, _, _, _, table = struct.unpack(
        '>6I', span(raw, entry - BASE, 24))
    if not 0 < count <= 40:
        raise ValueError('Unexpected SDK field count')
    fields = {index: (bit, width) for index, bit, width in
              struct.iter_unpack('>IHH', span(raw, table - BASE, count * 8))}
    return {'id': register, 'offset': hex(offset), 'descriptor': hex(entry),
            'fields': {str(i): {'lsb': fields[i][0], 'width': fields[i][1]}
                       for i in wanted}}


def checked_window(path, raw, name, offset, size):
    with path.open() as stream:
        rows = [row for row in csv.DictReader(stream, delimiter='\t')
                if row['window'] == name]
    expected = list(range(offset, offset + size, 4))
    actual = [int(row['stock_address'], 16) for row in rows]
    if actual != expected or any(r['instruction'] == '<undecoded>' for r in rows):
        raise ValueError('Unexpected Ghidra window addresses or undecoded words')
    exported = b''.join(bytes.fromhex(r['relocated_bytes']) for r in rows)
    if exported != span(raw, offset, size):
        raise ValueError('Ghidra window bytes disagree with the library')
    return {'window_sha256': sha256(path.read_bytes()), 'words': len(rows)}


def inspect_library(path, export):
    raw = path.read_bytes()
    if sha256(raw) != LIBRARY_SHA256:
        raise ValueError('Unexpected HG1 librtk.so')
    with path.open('rb') as stream:
        elf = ELFFile(stream)
        dynamic = next(s for s in elf.iter_segments()
                       if isinstance(s, DynamicSegment))
        tags = {tag.entry.d_tag: tag.entry.d_val for tag in dynamic.iter_tags()}
        symbols = list(dynamic.iter_symbols())
        found = {symbol.name: symbol for symbol in symbols
                 if symbol.name in SYMBOLS}
        wrapper, dal = (found[name] for name in
                        ('rtk_gpon_autoDisTx_set', 'dal_rtl9602c_gpon_autoDisTx_set'))
        address, size = wrapper['st_value'], wrapper['st_size']
        if (address, size) != (0x93bb8, 176) or dal['st_value'] != 0x7579c:
            raise ValueError('Unexpected HG1 wrapper symbol')
        if next(elf.address_offsets(address, size), None) != address:
            raise ValueError('Wrapper address/file-offset mapping differs')

        # Check the PIC prologue and resolve each direct GOT load at the calls.
        if struct.unpack('>3I', span(raw, address, 12)) != (
                0x3c1c0007, 0x279c4238, 0x0399e021):
            raise ValueError('Unexpected MIPS PIC prologue')
        got = tags['DT_PLTGOT']
        gp = address + 0x70000 + 0x4238
        local = tags['DT_MIPS_LOCAL_GOTNO']
        first = tags['DT_MIPS_GOTSYM']
        count = local + tags['DT_MIPS_SYMTABNO'] - first
        got_offset = next(elf.address_offsets(got, count * 4))
        if gp != got + 0x7ff0:
            raise ValueError('PIC global pointer does not match the GOT')
        loads = (('socket', 0x93bdc, 0x93be8),
                 ('setsockopt', 0x93c04, 0x93c18),
                 ('close', 0x93c28, 0x93c2c))
        call_rows = []
        for name, load, call in loads:
            instruction = word(raw, load)
            if instruction >> 16 != 0x8f99 or word(raw, call) != 0x0320f809:
                raise ValueError('Unexpected GOT load or indirect call')
            slot = gp + s16(instruction)
            index = ((slot - got) // 4) - local + first
            if symbols[index].name != name:
                raise ValueError('Unexpected GOT symbol')
            call_rows.append({'name': name, 'got': hex(slot), 'site': hex(call)})
        if (word(raw, 0x93c14), word(raw, 0x93c1c)) != (0x24063103, 0xafa20010):
            raise ValueError('Unexpected command or stack-argument instruction')
        if (word(raw, 0x93c00), word(raw, 0x93c0c), word(raw, 0x93c10)) != (
                0x24020004, 0x00002821, 0x27a70030):
            raise ValueError('Unexpected level, size or argument pointer')
        get_slot = gp + s16(word(raw, 0x953e0))
        get_index = ((get_slot - got) // 4) - local + first
        if (word(raw, 0x953e0) >> 16 != 0x8f99 or
                word(raw, 0x953e4) != 0x24063103 or
                word(raw, 0x953f4) != 0x0320f809 or
                symbols[get_index].name != 'getsockopt'):
            raise ValueError('Unexpected counter getter socket option')

        # This is a lexical search inside this library's executable PT_LOAD.
        # It does not resolve computed addresses or decisions in callers.
        destinations = {address, dal['st_value']}
        displacement = {got + i * 4 - gp for i in range(count)
                        if word(raw, got_offset + i * 4) in destinations}
        direct, gp_loads = [], []
        for segment in elf.iter_segments():
            if segment['p_type'] != 'PT_LOAD' or not segment['p_flags'] & 1:
                continue
            start = segment['p_offset']
            end = start + segment['p_filesz']
            for offset in range(start, end - 3, 4):
                instruction, = struct.unpack_from('>I', raw, offset)
                pc = segment['p_vaddr'] + offset - start
                if instruction >> 26 in (2, 3) and target(pc, instruction) in destinations:
                    direct.append(hex(pc))
                if instruction >> 21 == 0x47c and s16(instruction) in displacement:
                    gp_loads.append(hex(pc))
    return {'sha256': LIBRARY_SHA256, 'wrapper': hex(address), 'bytes': size,
            'selector': '0x3103', 'argument_bytes': 4, 'calls': call_rows,
            'same_library_direct_jump_candidates': direct,
            'same_library_gp_relative_load_candidates': gp_loads,
            'matching_got_displacements': sorted(displacement),
            'ghidra': checked_window(export, raw, 'librtk_auto_dis_tx', address, size),
            'same_selector_getter': {
                'selector_site': '0x953e4', 'call': '0x953f4',
                'got': hex(get_slot), 'name': 'getsockopt',
                'ghidra': checked_window(export, raw, 'librtk_counter_get_option',
                                         0x953a8, 88),
            }}


def scan_rootfs(root):
    count = 0
    direct_imports = []
    definitions = []
    boot = []
    no_symbol_table = []
    for path in sorted(root.rglob('*')):
        if path.is_symlink() or not path.is_file():
            continue
        with path.open('rb') as stream:
            if stream.read(4) != b'\x7fELF':
                continue
            stream.seek(0)
            relative = path.relative_to(root).as_posix()
            elf = ELFFile(stream)
            dynamic = next((s for s in elf.iter_segments()
                            if isinstance(s, DynamicSegment)), None)
            count += 1
            if dynamic is not None and list(dynamic.iter_tags('DT_SYMTAB')):
                symbols = list(dynamic.iter_symbols())
            else:
                section = elf.get_section_by_name('.symtab')
                symbols = list(section.iter_symbols()) if section is not None else []
                if not symbols:
                    no_symbol_table.append(relative)
            for symbol in symbols:
                if symbol.name not in SYMBOLS:
                    continue
                entry = {'file': relative, 'symbol': symbol.name}
                if symbol['st_shndx'] == 'SHN_UNDEF':
                    direct_imports.append(entry)
                else:
                    definitions.append(entry)
            if relative in BOOT_PROGRAMS:
                names = {symbol.name for symbol in symbols}
                boot.append({'file': relative, 'sha256': sha256(path.read_bytes()),
                             'direct_setsockopt_import': 'setsockopt' in names,
                             'direct_dlsym_import': 'dlsym' in names})
    if {row['file'] for row in boot} != BOOT_PROGRAMS:
        raise ValueError('Expected startup programs are missing from the rootfs')
    return {'elf_files': count, 'direct_imports': direct_imports,
            'definitions': definitions, 'startup_programs': boot,
            'without_symbol_table': no_symbol_table}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--kernel', type=Path, required=True)
    ap.add_argument('--rootfs', type=Path, required=True)
    ap.add_argument('--user-export', type=Path, required=True)
    ap.add_argument('--output', type=Path, required=True)
    args = ap.parse_args()
    kernel = args.kernel.read_bytes()
    if sha256(kernel) != KERNEL_SHA256:
        raise ValueError('Unexpected stock HG1 kernel')
    if word(kernel, 0x80922920 + 0x6b8 - BASE) != 0x80140dd4:
        raise ValueError('Unexpected stock DAL init slot')
    calls = kernel_calls(kernel, (0x8015524c, 0x8013ce78))
    if calls != {'0x8015524c': ['0x80175d04'], '0x8013ce78': []}:
        raise ValueError('Unexpected stock aligned call candidates')
    fields = [kernel_fields(kernel, 17, (67,)),
              kernel_fields(kernel, 0x108, (736, 740))]
    if fields[0]['fields']['67'] != {'lsb': 19, 'width': 1}:
        raise ValueError('Unexpected OEM_EN field')
    if fields[1]['fields'] != {'736': {'lsb': 11, 'width': 1},
                              '740': {'lsb': 6, 'width': 2}}:
        raise ValueError('Unexpected WSDS_DIG_18 fields')
    report = {
        'status': 'PASS',
        'kernel_sha256': KERNEL_SHA256,
        'kernel_aligned_jump_candidates': calls,
        'stock_mapper_init': {'slot': '0x6b8', 'body': '0x80140dd4'},
        'register_fields': fields,
        'userspace_wrapper': inspect_library(
            args.rootfs / 'lib/librtk.so', args.user_export),
        'factory_rootfs_elf_scan': scan_rootfs(args.rootfs),
        'limits': [
            'The scope is the extracted stock image and selected local Ghidra windows.',
            'Symbol and aligned instruction scans do not resolve computed calls, raw syscalls, or a different installed root filesystem.',
            'The static evidence cannot establish invocation on a device or the electrical cause of the GPIO0 readback.',
        ],
    }
    with args.output.open('x') as stream:
        stream.write(json.dumps(report, indent=2) + '\n')
    print(json.dumps({
        'status': report['status'],
        'kernel_candidates': calls,
        'librtk_words': report['userspace_wrapper']['ghidra']['words'],
        'rootfs_elfs': report['factory_rootfs_elf_scan']['elf_files'],
        'direct_imports': report['factory_rootfs_elf_scan']['direct_imports'],
    }))


if __name__ == '__main__':
    main()
