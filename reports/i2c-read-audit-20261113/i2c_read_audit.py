#!/usr/bin/env python3
"""Replay selected stock I2C calls with bounded, modeled I/O."""
from pathlib import Path
import argparse
import hashlib
import json
import sys

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--native-tree', type=Path, required=True,
                    help='local rtl9602c-linux research tree with its pinned evidence files')
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
NATIVE = args.native_tree.resolve()
sys.path.insert(0, str(NATIVE / 'tools'))
from gpon_mode_audit import ModeAudit, BASE, STACK, OUTPUT
from check_i2c_evidence import verify


class I2CReadAudit(ModeAudit):
    def __init__(self):
        super().__init__()
        self.contract = verify(json.loads((NATIVE / 'config/i2c-evidence-lock.json').read_text()))
        self.extra = {
            'sdk_i2c_read': (0x8015e290, 124),
            'dal_i2c_read': (0x801523ec, 380),
            'field_get': (0x80112e60, 380),
            'array_word_read': (0x80113804, 232),
            'array_word_write': (0x80113cdc, 232),
        }
        self.constants[0x8092373c] = 0x801523ec
        for address, size in self.extra.values():
            self.code.update({pc: self.words(pc, 1)[0]
                              for pc in range(address, address + size, 4)})

    def instruction(self, pc):
        self.pc = pc
        word = self.code[pc]
        if word >> 26 == 16:
            rs, rt, rd = (word >> 21) & 31, (word >> 16) & 31, (word >> 11) & 31
            if rd != 12 or word & 0x7ff or rs not in (0, 4):
                raise ValueError('unreviewed CP0 operation')
            if rs == 0:
                self.r[rt] = self.status
            else:
                self.status = self.r[rt]
                self.irq_states.append(self.status)
            return False, None
        return super().instruction(pc)

    def boundary(self, pc):
        if getattr(self, 'event_call', False):
            if pc not in (0x80165a84, 0x80165af8):
                raise ValueError('unreviewed I2C call boundary ' + hex(pc))
            self.io_boundaries.add(pc)
        if pc == 0x80165af8:
            address = self.r[4]
            if address == 0xc4:
                self.registers[address] = 5 if not self.polls else 1
                self.polls += 1
            elif address == 0xcc:
                self.registers[address] = self.reply
        return super().boundary(pc)

    def read_event(self, reg, reply, initialized=1, stack_seed=0xa5):
        # Establish the inherited interpreter's checked SDK context. This
        # prelude only executes the stock HAL/version helpers in the model.
        self.event_call = False
        self.run(operation='version_get')
        self.event_call = True
        self.io_boundaries = set()
        self.stack = bytearray([stack_seed] * 8192)
        self.written = bytearray(8192)
        self.trace, self.actions, self.events, self.uninitialized, self.visited = [], [], [], [], set()
        self.action_accesses, self.action_callers = [], []
        self.registers = {0x23008: 0x8000001e}
        self.globals[0x80960fb0] = initialized
        self.globals[0x80961b50] = 0
        self.status = 0x00400001
        self.irq_states = []
        self.polls = 0
        self.reply = reply
        self.output[:] = b'\xa5' * len(self.output)
        self.r = [0] * 32
        self.r[29], self.r[31] = STACK + 0x1f80, 0x7fffffff
        self.r[4:8] = [1, 0x55, reg, OUTPUT]
        pc = 0x8015e290
        for _ in range(100000):
            if pc == 0x7fffffff:
                break
            self.pc = pc
            if pc not in self.code:
                self.boundary(pc)
                for index in (*range(1, 16), 24, 25):
                    if index != 2:
                        self.r[index] = 0xa5000000 + index
                pc = self.r[31]
                continue
            self.visited.add(pc)
            branch, target = self.instruction(pc)
            if branch:
                self.visited.add(pc + 4)
                delayed, _ = self.instruction(pc + 4)
                if delayed:
                    raise ValueError('branch in delay slot')
                pc = target
            else:
                pc += 4
        else:
            raise ValueError('instruction budget exceeded')
        assert self.status == 0x00400001
        # The stock generic field setter reads the preceding stack word while
        # updating the slave-address field. Keep that access visible; do not
        # treat it as initialized or silently substitute a zero. The inherited
        # model rejects every other uninitialized access, and the seed sweep
        # below checks this case's observable result and I/O trace.
        assert len(self.uninitialized) == (1 if initialized else 0), self.uninitialized
        assert not any(row[0].startswith('gpio') for row in self.trace)
        assert all(row[1] in (0x23008, 0xbc, 0xc4, 0xcc) for row in self.trace)
        value = int.from_bytes(self.output[:4], 'big')
        assert self.r[2] == (0 if initialized else 15)
        assert value == (reply if initialized else 0xa5a5a5a5)
        if initialized:
            assert self.polls == 2
            assert ['write', 0xbc, reg] in self.trace
            assert ['read', 0xcc, reply] in self.trace
        else:
            assert not self.trace
        return dict(register=hex(0x300 + reg), modeled_reply=reply,
                    initialized=bool(initialized), result=self.r[2], output=value,
                    trace=self.trace, irq_status_writes=[hex(n) for n in self.irq_states],
                    unique_instruction_addresses=len(self.visited),
                    modeled_call_boundaries=[hex(n) for n in sorted(self.io_boundaries)],
                    uninitialized_stack_reads=self.uninitialized.copy(), gpio_accesses=0)


audit = I2CReadAudit()
cases = [audit.read_event(0x84, 0x30), audit.read_event(0x85, 0xa0),
         audit.read_event(0x85, 0xa0, initialized=0)]
for seed in range(256):
    for reference, (reg, reply, initialized) in zip(cases, ((0x84, 0x30, 1), (0x85, 0xa0, 1), (0x85, 0xa0, 0))):
        assert audit.read_event(reg, reply, initialized, stack_seed=seed) == reference
report = dict(status='PASS', stock_sha256=audit.contract['stock_sha256'],
              gpio_accesses_in_modeled_calls=0, cases=cases,
              stack_seed_invariance_cases=768,
              additional_spans=[dict(name=name, address=hex(address), bytes=size,
                                     sha256=hashlib.sha256(audit.data[address-BASE:address-BASE+size]).hexdigest())
                                for name, (address, size) in audit.extra.items()],
              interpreter_sources=[dict(path=name, sha256=hashlib.sha256((NATIVE/'tools'/name).read_bytes()).hexdigest())
                                   for name in ('gpon_mode_audit.py', 'rtl8290b_stock_trace.py',
                                                'check_i2c_evidence.py', 'check_watchdog_evidence.py', 'isa_audit.py')],
              evidence_locks=[dict(path=name, sha256=hashlib.sha256((NATIVE/'config'/name).read_bytes()).hexdigest())
                              for name in ('gpon-mode-lock.json', 'i2c-evidence-lock.json')],
              limits=['Executes original API, DAL and register-addressing instructions with modeled MMIO and CP0 status.',
                      'The observed optical response bytes are inputs, not optical hardware emulation.',
                      'The stock field setter reads an unwritten adjacent stack word; all 256 uniform stack seeds produce the same result and I/O trace in these cases.',
                      'No interrupt delivery, concurrent kernel writer, pin level or I2C electrical behavior is modeled.',
                      'Does not explain the physical GPIO0 transition or authorize bypassing activation checks.'])
out = args.output
out.write_text(json.dumps(report, indent=2) + '\n')
print(json.dumps(report, indent=2))
