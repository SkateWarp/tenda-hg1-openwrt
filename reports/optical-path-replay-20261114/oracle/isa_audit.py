#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Bounded MIPS32-word audit of ELF32 big-endian executable sections.

Opcode matches are candidates: executable sections can contain literal data and
unreachable code. Absence of listed words is not proof of Lexra compatibility.
"""
import argparse
import collections
import hashlib
import json
import os
from pathlib import Path
import stat
import struct
import subprocess
import sys

MAX_FILE_BYTES = 256 * 1024 * 1024
MAX_SECTIONS = 65536
MAX_STRING_BYTES = 1024 * 1024
CHUNK = 1024 * 1024
FORBIDDEN = frozenset(("lwl", "lwr", "swl", "swr"))
OPCODES = {0x22: "lwl", 0x26: "lwr", 0x2a: "swl", 0x2e: "swr",
           0x30: "ll", 0x38: "sc", 0x2f: "cache"}
NOTES = {
    "lwl": "Unaligned merge load: unsupported on the target; candidate blocker.",
    "lwr": "Unaligned merge load: unsupported on the target; candidate blocker.",
    "swl": "Unaligned merge store: unsupported on the target; candidate blocker.",
    "swr": "Unaligned merge store: unsupported on the target; candidate blocker.",
    "ll": "Atomic load-linked: confirm CPU implementation and LL/SC configuration.",
    "sc": "Atomic store-conditional: confirm CPU implementation and LL/SC configuration.",
    "sync": "Memory barrier: confirm target instruction support and required ordering.",
    "cache": "Cache operation: encoding is not proof of the correct Lexra cache protocol.",
    "eret": "Exception return: verify target CP0/exception model before using this path.",
}


class AuditError(ValueError):
    pass


def read_at(fd, offset, size, total):
    if offset < 0 or size < 0 or offset > total or size > total - offset:
        raise AuditError("ELF range exceeds file bounds")
    result = os.pread(fd, size, offset)
    if len(result) != size:
        raise AuditError("short read; source changed during audit")
    return result


def decode(word):
    instruction = OPCODES.get(word >> 26)
    if instruction:
        return instruction
    if word & 0xfffff83f == 0x0000000f:
        return "sync"
    if word == 0x42000018:
        return "eret"
    return None


def executable_sections(fd, total):
    header = read_at(fd, 0, 52, total)
    if header[:7] != b"\x7fELF\x01\x02\x01":
        raise AuditError("requires ELF32 big-endian version 1")
    h = struct.unpack_from(">HHIIIIIHHHHHH", header, 16)
    etype, machine, version, entry, phoff, shoff, flags, ehsize, phent, phnum, shent, shnum, shstr = h
    if machine != 8 or version != 1 or ehsize != 52 or etype not in (1, 2, 3):
        raise AuditError("requires MIPS relocatable, executable, or shared ELF32")
    if flags & (0x02000000 | 0x04000000):
        raise AuditError("microMIPS/MIPS16 ELF flag; fixed-width decoding is unsupported")
    if not shoff or shent < 40:
        raise AuditError("missing or invalid section table; executable code cannot be identified")

    def section(index):
        return struct.unpack(">10I", read_at(fd, shoff + index * shent, 40, total))

    zero = section(0)
    if shnum == 0:
        shnum = zero[5]
    if shstr == 0xffff:
        shstr = zero[6]
    if not 0 < shnum <= MAX_SECTIONS or shnum > (total - shoff) // shent:
        raise AuditError("section count or table exceeds bounds")
    strings = b""
    if shstr:
        if shstr >= shnum:
            raise AuditError("section-name index exceeds section count")
        names = section(shstr)
        if names[1] != 3 or names[5] > MAX_STRING_BYTES:
            raise AuditError("invalid or oversized section-name table")
        strings = read_at(fd, names[4], names[5], total)
    result = []
    for index in range(shnum):
        sh = section(index)
        if not sh[2] & 4 or not sh[5]:
            continue
        if sh[1] != 1:
            raise AuditError("executable section has unsupported non-PROGBITS type")
        if sh[2] & 0x800:
            raise AuditError("compressed executable sections are unsupported")
        if sh[4] > total or sh[5] > total - sh[4]:
            raise AuditError("executable section exceeds file bounds")
        if sh[5] > 0x100000000 - sh[3]:
            raise AuditError("executable section wraps the 32-bit address space")
        if sh[3] % 4 or sh[5] % 4:
            raise AuditError("executable section address/size is not word aligned")
        name = f"section-{index}"
        if strings:
            if sh[0] >= len(strings):
                raise AuditError("section-name offset exceeds string table")
            end = strings.find(b"\0", sh[0])
            if end < 0:
                raise AuditError("unterminated section name")
            name = strings[sh[0]:end].decode("utf-8", "replace")
        result.append({"index": index, "name": name, "address": sh[3],
                       "offset": sh[4], "size": sh[5]})
    if not result:
        raise AuditError("no nonempty executable sections; nothing to audit")
    by_offset = sorted(result, key=lambda s: s["offset"])
    for left, right in zip(by_offset, by_offset[1:]):
        if left["offset"] + left["size"] > right["offset"]:
            raise AuditError("overlapping executable sections")
    return {"type_id": etype, "flags": f"0x{flags:08x}",
            "entry_address": f"0x{entry:08x}"}, result


def audit(path, max_examples=32):
    if not 0 <= max_examples <= 4096:
        raise AuditError("max_examples must be between 0 and 4096")
    # O_NONBLOCK prevents a concurrent replacement with a FIFO from blocking.
    fd = os.open(path, os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW | os.O_NONBLOCK)
    try:
        before = os.fstat(fd)
        if not stat.S_ISREG(before.st_mode):
            raise AuditError("input is not a regular file")
        if before.st_size > MAX_FILE_BYTES:
            raise AuditError("input exceeds 256 MiB audit limit")
        total = before.st_size
        elf, sections = executable_sections(fd, total)
        digest = hashlib.sha256()
        for offset in range(0, total, CHUNK):
            digest.update(read_at(fd, offset, min(CHUNK, total - offset), total))
        counts = collections.Counter()
        examples = collections.defaultdict(list)
        section_reports = []
        for section in sections:
            per_section = collections.Counter()
            for start in range(0, section["size"], CHUNK):
                block = read_at(fd, section["offset"] + start,
                                min(CHUNK, section["size"] - start), total)
                for index, (word,) in enumerate(struct.iter_unpack(">I", block)):
                    instruction = decode(word)
                    if not instruction:
                        continue
                    relative = start + index * 4
                    counts[instruction] += 1
                    per_section[instruction] += 1
                    if len(examples[instruction]) < max_examples:
                        examples[instruction].append({"section": section["name"],
                            "section_index": section["index"],
                            "address": f"0x{section['address'] + relative:08x}",
                            "file_offset": section["offset"] + relative,
                            "word": f"0x{word:08x}"})
            section_reports.append({**section, "counts": dict(sorted(per_section.items()))})
        after = os.fstat(fd)
        if (before.st_size, before.st_mtime_ns, before.st_ctime_ns) != (after.st_size, after.st_mtime_ns, after.st_ctime_ns):
            raise AuditError("input changed during audit; results discarded")
        return {"schema_version": 1, "path": str(Path(path).absolute()),
                "sha256": digest.hexdigest(), "size": total, "elf": elf,
                "scanned_bytes": sum(s["size"] for s in sections),
                "sections": section_reports, "counts": dict(sorted(counts.items())),
                "forbidden_candidates": sum(counts[op] for op in FORBIDDEN),
                "unknown_candidates": sum(n for op, n in counts.items() if op not in FORBIDDEN),
                "findings": {op: {"classification": "blocker_candidate" if op in FORBIDDEN else "requires_cpu_evidence",
                    "reason": NOTES[op], "count": counts[op], "examples": examples[op],
                    "omitted_examples": counts[op] - len(examples[op])} for op in sorted(counts)},
                "limitations": ["Opcode matches may be literal pools or unreachable code; inspect control flow.",
                    "Only listed MIPS instruction words are checked; this is not a complete ISA audit.",
                    "ELF flags and executable-section labels do not prove instruction compatibility.",
                    "Matching CACHE opcodes do not validate cache hazards, geometry, or maintenance semantics."]}
    finally:
        os.close(fd)


def add_disassembly(report, objdump, max_contexts=16):
    """Optional explicit host objdump: bounded windows, no shell or target execution."""
    if report["elf"]["type_id"] == 1:
        raise AuditError("optional disassembly requires linked ELF to avoid ambiguous section VMAs")
    windows = set()
    for instruction, finding in report["findings"].items():
        for example in finding["examples"]:
            section = next(s for s in report["sections"] if s["index"] == example["section_index"])
            address = int(example["address"], 16)
            windows.add((max(section["address"], address - 8),
                         min(section["address"] + section["size"], address + 12),
                         0 if instruction in FORBIDDEN else 1))
    grouped = []
    for start, end, priority in sorted(windows):
        if grouped and start <= grouped[-1][1] and end - grouped[-1][0] <= 256:
            grouped[-1][1] = max(end, grouped[-1][1])
            grouped[-1][2] = min(priority, grouped[-1][2])
        else:
            grouped.append([start, end, priority])
    contexts = []
    for start, end, priority in sorted(grouped, key=lambda window: (window[2], window[0]))[:max_contexts]:
        command = [objdump, "-d", "--start-address=" + hex(start), "--stop-address=" + hex(end),
                   "--", report["path"]]
        # The trusted host utility processes a bounded instruction window. Its
        # output is captured to a file, avoiding an unbounded Python pipe buffer.
        import tempfile
        with tempfile.TemporaryFile() as output:
            proc = subprocess.run(command, stdout=output, stderr=subprocess.STDOUT, timeout=10,
                                  check=False, env={**os.environ, "LC_ALL": "C"})
            output.seek(0)
            content = output.read(65537)
        if proc.returncode or len(content) > 65536:
            raise AuditError("host objdump failed or exceeded 64 KiB context output limit")
        contexts.append({"start": hex(start), "end": hex(end),
                         "priority": "blocker_candidate" if priority == 0 else "requires_cpu_evidence",
                         "text": content.decode("utf-8", "replace")})
    report["disassembly"] = {"tool": objdump, "contexts": contexts,
                              "omitted_windows": max(0, len(grouped) - max_contexts)}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("elf", type=Path)
    parser.add_argument("--strict", action="store_true", help="exit 1 for unaligned merge opcode candidates")
    parser.add_argument("--max-examples", type=int, default=32)
    parser.add_argument("--objdump", help="optional trusted host MIPS objdump executable for bounded contexts")
    args = parser.parse_args(argv)
    try:
        report = audit(args.elf, args.max_examples)
        if args.objdump:
            add_disassembly(report, args.objdump)
    except (OSError, AuditError, subprocess.TimeoutExpired) as exc:
        print(json.dumps({"error": str(exc), "path": str(args.elf)}), file=sys.stderr)
        return 2
    print(json.dumps(report, sort_keys=True, indent=2))
    return 1 if args.strict and report["forbidden_candidates"] else 0


if __name__ == "__main__":
    sys.exit(main())
