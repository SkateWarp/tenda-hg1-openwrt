#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Qualify attribution of switch ALE decisions using an in-memory register model."""
import json
from dataclasses import dataclass, replace


class Unqualified(Exception):
    pass


@dataclass(frozen=True)
class Header:
    sid: int
    ingress: str = 'pon'
    vlan: int = 121
    session: int = 1642
    protocol: str = 'udp'
    source: tuple = ('192.0.2.40', 53421)
    destination: tuple = ('198.51.100.17', 42126)


@dataclass(frozen=True)
class Decision:
    translated: bool
    egress: str
    rewrite: tuple
    reason: str


OWNED = Header(sid=13)
SIBLING = replace(OWNED, sid=27)
ROUTED = Decision(True, 'lan', ('192.0.2.51', 9146), 'forward')
TRAPPED = Decision(False, 'cpu', (), 'service-acl')
UNMATCHED = Decision(False, 'cpu', (), 'no-napt-entry')


@dataclass(frozen=True)
class Settings:
    input_source: str = 'parser'
    capture_mode: str = 'disabled'
    guard_sid: int = -1


class RegisterModel:
    """Logical registers only. There are no MMIO addresses or physical backends."""
    engine = 'switch-ale'

    def __init__(self):
        self.settings = Settings()
        self.words = {'sid': 61}
        self.valid = False
        self.result_valid = False
        self.input = None
        self.output = None
        self.allowed = self.trapped = self.requests = 0

    def configure(self, settings):
        self.settings = settings

    def disarm(self):
        self.valid = False
        self.result_valid = False

    def write_input(self, header):
        for name, value in vars(header).items():
            if self.write_word(name, value) is not True:
                raise Unqualified('synthetic header word write failed')
        return True

    def write_word(self, name, value):
        self.words[name] = value
        return True

    def save_input(self):
        return dict(self.words)

    def restore_input(self, words):
        self.words = dict(words)

    def submit(self):
        self.requests += 1
        if self.settings.input_source != 'switch-user' or self.settings.capture_mode != 'single':
            raise Unqualified('wrong switch capture source')
        self.input = Header(**self.words)
        if self.input.sid == self.settings.guard_sid:
            self.allowed += 1
            self.output = ROUTED if self.input == OWNED else UNMATCHED
        else:
            self.trapped += 1
            self.output = TRAPPED
        self.valid = True
        self.result_valid = True
        return True

    def hits(self):
        return self.allowed, self.trapped


def sample(registers, header, expected, previous):
    registers.disarm()
    if registers.valid is not False or registers.result_valid is not False:
        raise Unqualified('capture did not disarm')
    before = registers.hits()
    if registers.write_input(header) is not True:
        raise Unqualified('synthetic header write unacknowledged')
    if registers.submit() is not True:
        raise Unqualified('switch submission unacknowledged')
    if registers.valid is not True or registers.result_valid is not True:
        raise Unqualified('missing fresh switch capture')
    if registers.input != header:
        raise Unqualified('captured switch header mismatch')
    decision = registers.output
    if decision == previous:
        raise Unqualified('switch output did not change')
    if decision != expected:
        raise Unqualified('unexpected switch decision')
    after = registers.hits()
    delta = tuple(new - old for new, old in zip(after, before))
    if delta != ((1, 0) if expected.translated else (0, 1)):
        raise Unqualified('missing or ambiguous ACL match')
    return {'sid': header.sid, 'translated': decision.translated,
            'egress': decision.egress, 'reason': decision.reason,
            'allow_hits': delta[0], 'trap_hits': delta[1]}


def qualify(registers):
    if registers.engine != 'switch-ale':
        raise Unqualified('requires switch ALE input and output')
    saved = registers.settings
    if saved.input_source != 'parser' or saved.capture_mode != 'disabled' or saved.guard_sid != -1:
        raise Unqualified('diagnostic resources busy')
    saved_words = registers.save_input()
    rows = []
    try:
        required = Settings('switch-user', 'single', OWNED.sid)
        registers.configure(required)
        if registers.settings != required:
            raise Unqualified('switch configuration readback mismatch')
        # Drain an unknown initial result. Start A from a verified opposite outcome.
        sample(registers, SIBLING, TRAPPED, None)
        previous = TRAPPED
        for header, expected in [(OWNED, ROUTED), (SIBLING, TRAPPED), (OWNED, ROUTED)]:
            rows.append(sample(registers, header, expected, previous))
            previous = expected
    finally:
        try:
            registers.disarm()
            registers.restore_input(saved_words)
        finally:
            registers.configure(saved)
        if (registers.valid is not False or registers.result_valid is not False or
                registers.settings != saved or registers.save_input() != saved_words):
            raise Unqualified('switch configuration restoration failed')
    return rows


if __name__ == '__main__':
    print(json.dumps({'scope': 'host register simulation', 'asic_executed': False,
                      'samples': qualify(RegisterModel())}, indent=2))
