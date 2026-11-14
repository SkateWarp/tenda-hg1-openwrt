#!/usr/bin/env python3
"""Build offline observers for the pinned original HG1 kernel."""
import argparse
import hashlib
import io
import json
from pathlib import Path
import struct
import subprocess

from capstone import CS_ARCH_MIPS, CS_MODE_BIG_ENDIAN, CS_MODE_MIPS32, Cs
from elftools.elf.elffile import ELFFile


KERNEL = "0a6653e78b44c12aa42c1e050b2444f390b8d1d9adeda81a576d2421f23e011d"
MODULE = "42c4bc1e8fa793d7c3091c565110f6646606adee4cc1cebabe270287c126975b"
SOURCE = Path(__file__).resolve().parent
EXPORTS = {
    "printk": (0x808e17fc, 0x8000449c),
    "msleep": (0x808e1b6c, 0x80021d8c),
    "jiffies": (0x808e196c, 0x80906be4),
    "kthread_create": (0x808e1df4, 0x8002d27c),
    "wake_up_process": (0x808e18d4, 0x80015324),
}
HOOKS = (
    (0x8015524c, 0x8f4, 0x8013ce78),
    (0x8015a49c, 0x668, 0x8013a488),
    (0x8015e008, 0xdec, 0x80146de4),
    (0x8015df90, 0xde0, 0x80146eb0),
    (0x8015df40, 0xdd8, 0x80146fec),
)
MAPPER = 0x80922920
FLAGS = [
    "-O2", "-march=r3000", "-mabi=32", "-G0", "-EB", "-mno-abicalls",
    "-fno-pic", "-msoft-float", "-ffreestanding", "-fno-builtin",
    "-fno-stack-protector", "-fno-tree-loop-distribute-patterns",
    "-ffunction-sections", "-fdata-sections", "-mlong-calls", "-Wall",
    "-Wextra", "-Werror",
]


def sha(data):
    return hashlib.sha256(data).hexdigest()


def checked(path, digest):
    raw = path.read_bytes()
    if sha(raw) != digest:
        raise ValueError("Unexpected input hash for " + path.name)
    return raw


def validate_kernel(raw):
    def words(addr, count):
        return struct.unpack_from(">" + "I" * count, raw, addr - 0x80000000)

    for export, (entry, target) in EXPORTS.items():
        actual, name = words(entry, 2)
        if (actual != target or not 0x80000000 <= name < 0x80000000 + len(raw)
                or not raw[name - 0x80000000:].startswith(export.encode() + b"\0")):
            raise ValueError("Unexpected kernel export " + export)
    for wrapper, offset, target in HOOKS:
        expected = (0x3c028096, 0x8c420ae0, 0x8c420004, 0x8c590000 | offset,
                    0x17200003, 0x24020012, 0x03e00008, 0, 0x03200008, 0)
        if words(wrapper, 10) != expected or words(MAPPER + offset, 1) != (target,):
            raise ValueError("Unexpected wrapper or map at " + hex(wrapper))
    if (words(0x80925078, 4) != (0x02000000, 0x27e8, 0x3726, 0x80171a40)
            or words(0x80171a40, 1) != (0x27bdf710,)
            or words(0x801729f4, 1) != (0x24023103,)
            or words(0x80175d04, 2) != (0x0c055493, 0)):
        raise ValueError("Unexpected stock socket-option dispatch")


def validate_module(raw, name, entry, imports):
    elf = ELFFile(io.BytesIO(raw))
    if (elf.elfclass != 32 or elf.little_endian or elf["e_machine"] != "EM_MIPS"
            or elf["e_type"] != "ET_REL" or elf["e_flags"] & 0xf0000000):
        raise ValueError("Unexpected module ABI")
    symbols = elf.get_section_by_name(".symtab")
    undefined = {s.name for s in symbols.iter_symbols()
                 if s.name and s["st_shndx"] == "SHN_UNDEF"}
    if undefined != imports:
        raise ValueError("Unexpected imports: " + repr(sorted(undefined)))
    descriptor = elf.get_section_by_name(".gnu.linkonce.this_module")
    expected = bytearray(264)
    expected[12:12 + len(name)] = name.encode()
    if descriptor.data() != expected:
        raise ValueError("Unexpected module descriptor")
    rel = elf.get_section_by_name(".rel.gnu.linkonce.this_module")
    relocations = [(r["r_offset"], r["r_info_type"],
                    symbols.get_symbol(r["r_info_sym"]).name) for r in rel.iter_relocations()]
    if relocations != [(188, 2, entry)]:
        raise ValueError("Unexpected descriptor relocations")
    if b"vermagic=2.6.30.9 mod_unload RLX 32BIT \0" not in elf.get_section_by_name(".modinfo").data():
        raise ValueError("Unexpected module vermagic")

    decoder = Cs(CS_ARCH_MIPS, CS_MODE_MIPS32 | CS_MODE_BIG_ENDIAN)
    words = 0
    for section in elf.iter_sections():
        if not section["sh_flags"] & 4:
            continue
        instructions = list(decoder.disasm(section.data(), 0))
        if len(instructions) * 4 != section["sh_size"]:
            raise ValueError("Undecoded instruction in " + section.name)
        for ins in instructions:
            if (ins.mnemonic in {"lwl", "lwr", "swl", "swr", "ll", "sc", "di", "ei", "eret"}
                    or ins.mnemonic.startswith(("lwc", "swc", "ldc", "sdc"))):
                raise ValueError("Unsupported RLX opcode " + ins.mnemonic)
            word, = struct.unpack(">I", ins.bytes)
            if word >> 26 == 16:
                if ((word >> 21) & 31 not in (0, 4)
                        or (word >> 11) & 31 != 12 or word & 0x7ff):
                    raise ValueError("Unexpected CP0 operation")
        words += len(instructions)
    return {"sha256": sha(raw), "bytes": len(raw), "instruction_words": words,
            "imports": sorted(imports)}


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("kernel", "stock-module", "toolchain", "output"):
        p.add_argument("--" + name, type=Path, required=True)
    args = p.parse_args()
    stock = ELFFile(io.BytesIO(checked(args.stock_module, MODULE)))
    if (stock.get_section_by_name(".gnu.linkonce.this_module")["sh_size"] != 264
            or b"vermagic=2.6.30.9 mod_unload RLX 32BIT \0"
            not in stock.get_section_by_name(".modinfo").data()):
        raise ValueError("Unexpected pinned stock descriptor")
    validate_kernel(checked(args.kernel, KERNEL))
    out = args.output
    out.mkdir(parents=True)

    def run(tool, *argv):
        subprocess.run([str(args.toolchain / ("mips-linux-" + tool)), *map(str, argv)],
                       check=True)

    reports = {}
    for file, name, entry, imports, defs in (
        ("watch", "hg1_start_watch", "hg1_startup_watch_init", set(EXPORTS), []),
        ("report", "hg1_start_report", "hg1_startup_report_init",
         {"printk", "hg1_startup_watch_close"}, ["-DHG1_WATCH_REPORT"]),
    ):
        obj, metadata = out / (file + ".o"), out / (file + "-module.o")
        module = out / (name + ".ko")
        run("gcc", *FLAGS, "-c", SOURCE / (file + ".c"), "-o", obj)
        run("gcc", *FLAGS, *defs, "-c", SOURCE / "module.S", "-o", metadata)
        run("ld", "-r", "-m", "elf32btsmip", "-o", module, obj, metadata)
        reports[module.name] = validate_module(module.read_bytes(), name, entry, imports)
    result = {"status": "PASS", "kernel_sha256": KERNEL, "stock_module_sha256": MODULE,
              "observer_source_sha256": sha((SOURCE / "watch.c").read_bytes()), "modules": reports}
    (out / "build.json").write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps(result))


if __name__ == "__main__":
    main()
