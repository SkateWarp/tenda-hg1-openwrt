"""Read pinned original code and private trace; emit no unit parameters."""
import argparse
import hashlib
import io
import json
from pathlib import Path
import struct
from elftools.elf.elffile import ELFFile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--module', type=Path, required=True)
parser.add_argument('--trace', type=Path, required=True,
                    help='Private parsed output of the original-driver runtime observer')
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
module = args.module.read_bytes()
assert hashlib.sha256(module).hexdigest() == '42c4bc1e8fa793d7c3091c565110f6646606adee4cc1cebabe270287c126975b'
elf = ELFFile(io.BytesIO(module))
symbols = elf.get_section_by_name('.symtab')
def function(name, instructions, targets):
    section = elf.get_section_by_name('.text.'+name)
    data = section.data()
    for address, word in instructions.items():
        assert struct.unpack_from('>I', data, address)[0] == word
    rel = elf.get_section_by_name('.rel.text.'+name)
    relocations = {r['r_offset']: symbols.get_symbol(r['r_info_sym']).name for r in rel.iter_relocations()}
    for address, target in targets.items():
        assert relocations[address] == target
    return {'section': section.name, 'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest(),
            'instructions': {hex(k): '%08x'%v for k,v in instructions.items()},
            'relocation_targets': {hex(k):v for k,v in targets.items()},
            'references_fsu_flag': 'fsu_flag' in relocations.values()}

evidence = [
    function('europa_ddmi_polling_thread', {0x44:0x0260f809,0x58:0x2404012c,0x64:0x1040fff6},
             {0x20:'update_ddmi',0x24:'schedule_timeout',0x1c:'kthread_should_stop'}),
    function('update_ddmi', {0x18:0x24050010,0x20:0x24040253,0x30:0x14400030,0x44:0x24040268},
             {0x10:'drv_getAsicRegBits',0x48:'ddmi_tx_power',0x74:'ddmi_rx_power',
              0x94:'ddmi_tx_bias',0xa4:'ddmi_temperature',0xc8:'ddmi_vcc'}),
    function('rtl8290b_fsuDoneFlag_check',
             {0x28:0x2404024d,0x34:0x240500b0,0x44:0x2404031d,
              0x4c:0x3044003c,0x54:0x30440030,0x58:0x24030030},
             {0x14:'fsu_flag',0x24:'rtl8290b_setReg',0x38:'rtl8290b_getReg'}),
]
assert not evidence[0]['references_fsu_flag'] and not evidence[1]['references_fsu_flag']
trace = json.loads(args.trace.read_text())
rows = trace['rows']; groups = {}
for row in rows:
    groups.setdefault(row['ctx'], []).append(row)
loop = [group for group in groups.values() if len(group) == 202]
assert len(loop) == 1
loop = loop[0]
assert all(r['phase'] == 1 and not r['ret'] for r in loop)
for write, read in zip(loop[::2], loop[1::2]):
    assert (write['op'],write['a'],write['b'],write['c'],write['value']) == (2,1,0x54,0x4d,0xb0)
    assert (read['op'],read['a'],read['b'],read['c']) == (1,1,0x55,0x1d)
    assert read['value'] == 0x43 and read['value'] & 0x30 != 0x30
ddmi = [group for group in groups.values() if len(group) == 255]
assert len(ddmi) == 1
ddmi = ddmi[0]
assert [(r['op'],r['b'],r['c']) for r in ddmi[:7]] == [
    (1,0x54,0x53),(1,0x54,0x68),(1,0x54,0x4b),(2,0x54,0x4b),
    (1,0x54,0x4a),(2,0x54,0x4a),(2,0x54,0x12)]
assert not ddmi[0]['value'] & 0x10
assert ddmi[0]['enter'] < loop[0]['enter'] < ddmi[-1]['leave'] < loop[-1]['leave']
assert sum(r['phase'] == 0 for r in ddmi) == 24
report = dict(status='PASS_PINNED_CODE_AND_RUNTIME_COMPARISON',
    original_module_sha256=hashlib.sha256(module).hexdigest(), functions=evidence,
    observed_pending_fsu_polls=101, fsu_selector='0xb0', fsu_status='0x43',
    fsu_completion_mask='0x30', fsu_completion_value='0x30',
    other_context_calls_with_ddmi_entry_sequence=255,
    ddmi_sequence_calls_before_initializer_return=24,
    ddmi_sequence_overlaps_pending_fsu_poll_window=True,
    context_identification='Inferred from the captured operation sequence and pinned code; no task name was captured.',
    consequence='Full FSU completion is not a prerequisite for the original DDMI cycle. The cycle-specific busy and ERC checks remain separate.',
    unit_parameters_exported=False, hardware_access_in_audit=False,
    activation_failure_resolved=False)
args.output.write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps({k:report[k] for k in ('status','observed_pending_fsu_polls',
    'other_context_calls_with_ddmi_entry_sequence','ddmi_sequence_calls_before_initializer_return',
    'ddmi_sequence_overlaps_pending_fsu_poll_window')},indent=2))
