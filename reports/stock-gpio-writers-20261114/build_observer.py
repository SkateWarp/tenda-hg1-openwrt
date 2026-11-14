from pathlib import Path
import argparse
import hashlib
import io
import json
import struct
import subprocess as sp
import sys

from elftools.elf.elffile import ELFFile
from capstone import Cs, CS_ARCH_MIPS, CS_MODE_MIPS32, CS_MODE_BIG_ENDIAN

parser = argparse.ArgumentParser(description='Build the pinned observer; never loads it or accesses hardware.')
parser.add_argument('--module', type=Path, required=True)
parser.add_argument('--kernel', type=Path, required=True)
parser.add_argument('--toolchain', type=Path, required=True, help='Directory containing mips-linux-gcc and binutils')
parser.add_argument('--timing-lock', type=Path, required=True)
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
SOURCE = Path(__file__).resolve().parent
ROOT = args.output.resolve()
ROOT.mkdir(parents=True, exist_ok=True)
TC = args.toolchain.resolve()
ORIGINAL = args.module
EXPECTED = '42c4bc1e8fa793d7c3091c565110f6646606adee4cc1cebabe270287c126975b'
KERNEL = args.kernel
KERNEL_SHA = '0a6653e78b44c12aa42c1e050b2444f390b8d1d9adeda81a576d2421f23e011d'
rtk_names = ['i2c_read', 'i2c_write', 'gpio_databit_set', 'gpio_mode_set',
             'gpio_state_set', 'gpio_intr_set', 'i2c_init', 'i2c_enable_set',
             'i2c_enable_get', 'i2c_width_set', 'i2c_width_get', 'i2c_clock_set',
             'i2c_clock_get', 'irq_gpioISR_register', 'irq_gpioISR_unregister']
redirect = {**{'rtk_'+name: 'hg1_trace_'+name for name in rtk_names},
            'ioal_mem32_read': 'hg1_trace_mem32_read', 'ioal_mem32_write': 'hg1_trace_mem32_write'}
raw = ORIGINAL.read_bytes()
kernel = KERNEL.read_bytes()
assert hashlib.sha256(raw).hexdigest() == EXPECTED
assert hashlib.sha256(kernel).hexdigest() == KERNEL_SHA
assert not (ROOT / 'europa_window.ko').exists()
assert not (ROOT / 'hg1_gpio_watch.ko').exists()

def words(address, count):
    return struct.unpack_from('>' + 'I' * count, kernel, address - 0x80000000)

def export(name, entry, address, name_address):
    assert words(entry, 2) == (address, name_address)
    assert kernel[name_address-0x80000000:name_address-0x80000000+len(name)+1] == name.encode()+b'\0'
    return dict(name=name, entry=hex(entry), address=hex(address), name_address=hex(name_address))

exports = [export('msleep', 0x808e1b6c, 0x80021d8c, 0x808ea4dc),
           export('jiffies', 0x808e196c, 0x80906be4, 0x808ea06d)]
assert words(0x800046b0, 4) == (0x40106000, 0x3601001f, 0x3821001f, 0x40816000)
assert words(0x80004714, 6) == (0x40016000, 0x32100001, 0x3421001f, 0x3821001f, 0x02018025, 0x40906000)
assert words(0x80021d8c, 13) == (
    0x27bdffe8, 0xafbf0014, 0x0c00713a, 0, 0x0800876b, 0x24420001,
    0x0c0013f0, 0, 0x1440fffd, 0x00402021, 0x8fbf0014, 0x03e00008, 0x27bd0018)
timing = json.loads(args.timing_lock.read_text())['stock_timing']
conversion = timing['functions']['msecs_to_jiffies']
assert timing['stock_hz'] == 100 and int(conversion['address'], 0) == 0x8001c4e8
offset = 0x1c4e8
assert hashlib.sha256(kernel[offset:offset+conversion['size']]).hexdigest() == conversion['sha256']
assert words(0x80906be4, 1)[0] == 0xffff8ad0
for wrapper, offset in [(0x8015e008, 0xdec), (0x8015df90, 0xde0), (0x8015df40, 0xdd8)]:
    assert words(wrapper, 10) == (
        0x3c028096, 0x8c420ae0, 0x8c420004, 0x8c590000 | offset,
        0x17200003, 0x24020012, 0x03e00008, 0, 0x03200008, 0)
for slot, original_callback in [(0x8092370c, 0x80146de4), (0x80923700, 0x80146eb0), (0x809236f8, 0x80146fec)]:
    assert words(slot, 1) == (original_callback,)
contract = dict(kernel_sha256=KERNEL_SHA, added_exports=exports, stock_hz=100,
                irq_save_reference='0x800046b0', irq_restore_reference='0x80004714',
                irq_contract='Match the stock Status low-five-bit masking and saved IE restoration; no DI/EI or LL/SC.',
                timestamp='Aligned volatile 32-bit jiffies reads; 10 ms resolution, wrap-aware deltas.',
                nominal_post_init_ms=1000, nominal_completion_waits=10, nominal_completion_wait_ms=10)
(ROOT / 'kernel-contract.json').write_text(json.dumps(contract, indent=2)+'\n')

flags = ['-O2', '-march=r3000', '-mabi=32', '-G0', '-EB', '-mno-abicalls', '-fno-pic',
         '-msoft-float', '-ffreestanding', '-fno-builtin', '-fno-stack-protector',
         '-fno-tree-slsr', '-fno-tree-loop-distribute-patterns', '-fno-builtin-memcpy',
         '-fno-builtin-memset', '-ffunction-sections', '-fdata-sections', '-mlong-calls',
         '-Wall', '-Wextra', '-Werror']
sp.run([str(TC/'mips-linux-gcc'), *flags, '-c', str(SOURCE/'observer.c'), '-o', str(ROOT/'observer.o')], check=True)
sp.run([str(TC/'mips-linux-gcc'), *flags, '-c', str(SOURCE/'mapper.c'), '-o', str(ROOT/'mapper.o')], check=True)
sp.run([str(TC/'mips-linux-gcc'), *flags, '-c', str(SOURCE/'module.S'), '-o', str(ROOT/'module.o')], check=True)
sp.run([str(TC/'mips-linux-ld'), '-r', '-m', 'elf32btsmip', '-o', str(ROOT/'hg1_gpio_watch.ko'),
        str(ROOT/'mapper.o'), str(ROOT/'module.o')], check=True)
observer = ELFFile(io.BytesIO((ROOT/'observer.o').read_bytes()))
mapper = ELFFile(io.BytesIO((ROOT/'mapper.o').read_bytes()))
md = Cs(CS_ARCH_MIPS, CS_MODE_MIPS32 | CS_MODE_BIG_ENDIAN)
cp0_sites = []
for object_name, section in [(name, sec) for name, obj in [('observer', observer), ('mapper', mapper)]
                             for sec in obj.iter_sections()]:
    if not section['sh_flags'] & 4:
        continue
    instructions = list(md.disasm(section.data(), 0))
    assert sum(i.size for i in instructions) == section['sh_size']
    assert not any(i.mnemonic in ['lwl','lwr','swl','swr','ll','sc','di','ei','eret'] or
                   i.mnemonic.startswith(('lwc','swc','ldc','sdc')) for i in instructions)
    code = struct.unpack('>'+'I'*(section['sh_size']//4), section.data())
    for index, word in enumerate(code):
        if word >> 26 != 16:
            continue
        assert ((word >> 21) & 31) in (0, 4) and (word >> 11) & 31 == 12 and word & 0x7ff == 0
        if ((word >> 21) & 31) != 0:
            continue
        # Verify the exact contiguous inline assembly, including all explicit
        # hazard NOPs, independently of the compiler's chosen GPR numbers.
        cur = (word >> 16) & 31
        assert code[index+1] == 0
        next_word = code[index+2]
        if next_word >> 26 == 0x0d:
            tmp = (next_word >> 16) & 31
            expected = [0x3400001f | (cur << 21) | (tmp << 16),
                        0x3800001f | (tmp << 21) | (tmp << 16),
                        0x40806000 | (tmp << 16), 0, 0, 0]
            kind = 'save'
        else:
            enabled = (next_word >> 16) & 31
            assert next_word >> 26 == 0x0c and next_word & 0xffff == 1
            expected = [next_word, 0x3400001f | (cur << 21) | (cur << 16),
                        0x3800001f | (cur << 21) | (cur << 16),
                        (cur << 21) | (enabled << 16) | (cur << 11) | 0x25,
                        0x40806000 | (cur << 16), 0, 0, 0]
            kind = 'restore'
        assert list(code[index+2:index+2+len(expected)]) == expected
        cp0_sites.append(dict(object=object_name, section=section.name, offset=hex(index*4), kind=kind))
assert any(s['kind']=='save' for s in cp0_sites) and any(s['kind']=='restore' for s in cp0_sites)
sp.run([str(TC/'mips-linux-objcopy'), *['--redefine-sym='+a+'='+b for a,b in redirect.items()],
        str(ORIGINAL), str(ROOT/'stock-renamed.o')], check=True)
sp.run([str(TC/'mips-linux-ld'), '-r', '-m', 'elf32btsmip', '-o', str(ROOT/'linked.o'),
        str(ROOT/'stock-renamed.o'), str(ROOT/'observer.o')], check=True)
linked = bytearray((ROOT/'linked.o').read_bytes())
elf = ELFFile(io.BytesIO(linked)); sym = elf.get_section_by_name('.symtab')
indices = [i for i,s in enumerate(sym.iter_symbols()) if s.name == 'hg1_trace_init']
assert len(indices) == 1
rel = elf.get_section_by_name('.rel.gnu.linkonce.this_module'); patched = 0
for i, entry in enumerate(rel.iter_relocations()):
    if entry['r_offset'] != 0xbc:
        continue
    assert sym.get_symbol(entry['r_info_sym']).name == 'init_module' and entry['r_info_type'] == 2
    struct.pack_into('>I', linked, rel['sh_offset']+i*rel['sh_entsize']+4, (indices[0] << 8) | 2)
    patched += 1
assert patched == 1
old = ELFFile(io.BytesIO(raw)); new = ELFFile(io.BytesIO(linked)); checked = []
for section in old.iter_sections():
    if section['sh_flags'] & 4:
        other = new.get_section_by_name(section.name)
        assert other and other.data()[:section['sh_size']] == section.data(), section.name
        checked.append(section.name)
for name in ['.modinfo', '.gnu.linkonce.this_module', '.data']:
    a = old.get_section_by_name(name); b = new.get_section_by_name(name)
    assert b.data()[:a['sh_size']] == a.data(), name
assert new.get_section_by_name('.gnu.linkonce.this_module')['sh_size'] == 264
undefined = {s.name for s in new.get_section_by_name('.symtab').iter_symbols() if s['st_shndx'] == 'SHN_UNDEF' and s.name}
original_undefined = {s.name for s in old.get_section_by_name('.symtab').iter_symbols() if s['st_shndx'] == 'SHN_UNDEF' and s.name}
assert undefined == original_undefined | {'msleep', 'jiffies', 'hg1_gpio_arm', 'hg1_gpio_close'}
symbols = {s.name:s for s in observer.get_section_by_name('.symtab').iter_symbols() if s.name}
buffer_bytes = symbols['rows']['st_size']
assert buffer_bytes == 8192 * 104 and buffer_bytes < 1024 * 1024
companion_raw = (ROOT/'hg1_gpio_watch.ko').read_bytes()
companion = ELFFile(io.BytesIO(companion_raw))
companion_symbols = companion.get_section_by_name('.symtab')
companion_undefined = {s.name for s in companion_symbols.iter_symbols() if s['st_shndx'] == 'SHN_UNDEF' and s.name}
assert companion_undefined == {'printk', 'jiffies', 'msleep'}
metadata = companion.get_section_by_name('.gnu.linkonce.this_module')
original_metadata = old.get_section_by_name('.gnu.linkonce.this_module')
assert metadata['sh_size'] == original_metadata['sh_size'] == 264
expected = bytearray(264)
expected[12:12+len(b'hg1_gpio_watch\0')] = b'hg1_gpio_watch\0'
assert metadata.data() == expected
original_expected = bytearray(264)
original_expected[12:12+len(b'europa_drv\0')] = b'europa_drv\0'
assert original_metadata.data() == original_expected
original_relocations = [(r['r_offset'], old.get_section_by_name('.symtab').get_symbol(r['r_info_sym']).name, r['r_info_type'])
                        for r in old.get_section_by_name('.rel.gnu.linkonce.this_module').iter_relocations()]
assert original_relocations == [(0xbc, 'init_module', 2), (0x100, 'cleanup_module', 2)]
companion_relocations = [(r['r_offset'], companion_symbols.get_symbol(r['r_info_sym']).name, r['r_info_type'])
                         for r in companion.get_section_by_name('.rel.gnu.linkonce.this_module').iter_relocations()]
assert companion_relocations == [(0xbc, 'hg1_mapper_module_init', 2)]
magic = b'vermagic=2.6.30.9 mod_unload RLX 32BIT \0'
assert magic in old.get_section_by_name('.modinfo').data()
assert magic in companion.get_section_by_name('.modinfo').data()
assert companion.get_section_by_name('__ksymtab')['sh_size'] == 16
export_relocations = list(companion.get_section_by_name('.rel__ksymtab').iter_relocations())
assert [(r['r_offset'], companion_symbols.get_symbol(r['r_info_sym']).name, r['r_info_type'])
        for r in export_relocations if r['r_offset'] in (0, 8)] == [(0, 'hg1_gpio_arm', 2), (8, 'hg1_gpio_close', 2)]
assert companion.get_section_by_name('__ksymtab_strings').data() == b'hg1_gpio_arm\0hg1_gpio_close\0'
mapper_symbols = {s.name:s for s in mapper.get_section_by_name('.symtab').iter_symbols() if s.name}
assert mapper_symbols['gpio_rows']['st_size'] == 1024 * 92
(ROOT/'europa_window.ko').write_bytes(linked)
report = dict(status='PASS_STATIC_REVIEW_NOT_LOADED', original_sha256=EXPECTED,
              kernel_sha256=KERNEL_SHA, observer_source_sha256=hashlib.sha256((SOURCE/'observer.c').read_bytes()).hexdigest(),
              instrumented_sha256=hashlib.sha256(linked).hexdigest(), bytes=len(linked),
              original_executable_sections_unchanged=len(checked),
              module_metadata_and_original_data_unchanged=True,
              new_undefined_symbols=['jiffies','msleep','hg1_gpio_arm','hg1_gpio_close'], new_exports_verified=True,
              companion_sha256=hashlib.sha256(companion_raw).hexdigest(), companion_bytes=len(companion_raw),
              companion_source_sha256=hashlib.sha256((SOURCE/'mapper.c').read_bytes()).hexdigest(),
              companion_descriptor_source_sha256=hashlib.sha256((SOURCE/'module.S').read_bytes()).hexdigest(),
              companion_buffer_bytes=1024*92, companion_exit_callback=False,
              companion_exports=['hg1_gpio_arm','hg1_gpio_close'],
              mapper_runtime_contract='Exact wrapper instructions, validated root and mapper, and all three original callbacks before any pointer store.',
              mapper_ram_slots=['0x8092370c','0x80923700','0x809236f8'],
              observer_unsupported_opcodes=[], cp0_status_sequences_verified=cp0_sites,
              redirected_calls=list(redirect), capacity=8192, row_bytes=104,
              buffer_bytes=buffer_bytes, extra_peripheral_writes=False,
              output='All wrapped operations are reserved and completed under bounded local IRQ masking; SDK calls run with original IRQ state. Output follows capture sealing.',
              limitations=['Requires the pinned original single-CPU kernel.',
                           'Global tracing covers only the three GPIO mapper callbacks. Direct DAL/BSP calls and raw stores bypass it.',
                           'The companion must remain loaded until reboot so stale entries and late completions keep valid code and buffers.',
                           'Snapshot reads and wrapper overhead perturb timing; jiffies resolution is 10 ms.',
                           'A timed-out completion remains explicitly incomplete; late completions cannot modify sealed rows.',
                           'Raw values can include unit calibration and identity and must remain private.'])
(ROOT/'observer-build.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps({k:report[k] for k in ['status','instrumented_sha256','bytes','buffer_bytes','original_executable_sections_unchanged','new_undefined_symbols']},indent=2))
