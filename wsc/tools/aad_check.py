#!/usr/bin/env python3
"""Reject AAD/AAM instructions whose immediate is not decimal 10.

gcc-ia16 can use ``AAD n``/``AAM n`` for small multiply/divide sequences.  The
NEC V30MZ ignores the immediate and always uses base 10, so such an
instruction computes the wrong result.  This check disassembles every
executable section of a WSC ELF and fails on any AAD/AAM with an immediate
other than 10.  Base-10 AAD/AAM is harmless and allowed.

Jump tables are placed inside code sections by ``-mcs-jump-tables``.  A
linear disassembly would decode their entries as instructions (and can even
produce a false ``aam``), so after an indirect jump this tool locates the
table from the preceding bound check, validates its entries against the
section range, skips it, and resumes the disassembly at the first byte after
the table.  Only ELF sections with SHF_EXECINSTR are scanned, so jump tables
that the compiler placed in a read-only data section are never mistaken for
code either.

Exit status is 0 when the ELF is clean and 1 when a bad AAD/AAM is found.
"""

import argparse
import os
import re
import struct
import subprocess
import sys
from pathlib import Path

SHF_EXECINSTR = 0x4
SHT_SYMTAB = 2
SHN_UNDEF = 0
SHN_ABS = 0xFFF1
SHN_COMMON = 0xFFF2
SHN_XINDEX = 0xFFFF

INSTRUCTION_RE = re.compile(
    r"^\s*([0-9a-fA-F]+):\s+((?:[0-9a-fA-F]{2}\s)+)\s*(.*)$")
SECTION_RE = re.compile(r"^Disassembly of section (.+):$")
CMP_RE = re.compile(r"^cmp\s+\$((?:0x)?[0-9a-fA-F]+),")
SHL_RE = re.compile(r"^shl\s+\$0x([12]),")


class CheckError(Exception):
    pass


def u16(data, offset):
    return struct.unpack_from("<H", data, offset)[0]


def u32(data, offset):
    return struct.unpack_from("<I", data, offset)[0]


def c_string(data, offset):
    end = data.find(b"\0", offset)
    if end < 0:
        end = len(data)
    return data[offset:end].decode("utf-8", "replace")


def tool_path(name):
    override = os.environ.get(name.upper())
    if override:
        return Path(override)
    root = Path(os.environ.get("WONDERFUL_TOOLCHAIN", "/opt/wonderful"))
    path = root / "toolchain" / "gcc-ia16-elf" / "bin" / ("ia16-elf-" + name)
    if path.is_file():
        return path
    raise CheckError("cannot find ia16-elf-{} (set WONDERFUL_TOOLCHAIN)".format(
        name))


class Section:
    def __init__(self, index, name, sh_type, flags, addr, offset, size):
        self.index = index
        self.name = name
        self.type = sh_type
        self.flags = flags
        self.addr = addr
        self.offset = offset
        self.size = size
        self.data = b""

    @property
    def executable(self):
        return bool(self.flags & SHF_EXECINSTR)


class Instruction:
    def __init__(self, addr, raw, text):
        self.addr = addr
        self.raw = raw
        self.text = text
        self.mnemonic = text.split(None, 1)[0] if text else ""

    @property
    def end(self):
        return self.addr + len(self.raw)

    def __repr__(self):
        return "<{:04x} {}>".format(self.addr, self.text)


class Elf:
    def __init__(self, path):
        self.path = Path(path)
        data = self.path.read_bytes()
        if data[:4] != b"\x7fELF":
            raise CheckError("{} is not an ELF file".format(path))
        if data[4] != 1 or data[5] != 1:
            raise CheckError("{} is not a 32-bit little-endian ELF".format(path))
        self.data = data
        self.type = u16(data, 16)
        self.shnum = u16(data, 48)
        self.shstrndx = u16(data, 50)
        shoff = u32(data, 32)
        shentsize = u16(data, 46)
        if self.shnum == 0 or self.shstrndx == 0xFFFF:
            raise CheckError("extended ELF section numbering is not supported")

        raw_sections = []
        for index in range(self.shnum):
            base = shoff + index * shentsize
            if base + 40 > len(data):
                raise CheckError("truncated section header {}".format(index))
            (name, sh_type, flags, addr, offset, size, link, _info,
             _align, entsize) = struct.unpack_from("<IIIIIIIIII", data, base)
            raw_sections.append((name, sh_type, flags, addr, offset, size,
                                 link, entsize))

        shstrtab = raw_sections[self.shstrndx]
        self.names = data[shstrtab[4]:shstrtab[4] + shstrtab[5]]
        self.sections = []
        for index, (name, sh_type, flags, addr, offset, size, link,
                    entsize) in enumerate(raw_sections):
            section = Section(index, c_string(self.names, name), sh_type,
                              flags, addr, offset, size)
            if sh_type != 8:  # SHT_NOBITS has no file bytes
                section.data = data[offset:offset + size]
            self.sections.append(section)
            _ = link, entsize

    def executable_sections(self):
        return [section for section in self.sections
                if section.executable and section.size > 0]


def disassemble(elf, extra=()):
    argv = [str(tool_path("objdump")), "-d"]
    argv.extend(extra)
    argv.append(str(elf.path))
    proc = subprocess.run(argv, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, text=True)
    if proc.returncode != 0:
        detail = (proc.stderr or proc.stdout).strip().splitlines()
        raise CheckError("objdump failed: {}".format(
            detail[-1] if detail else "status {}".format(proc.returncode)))
    result = {}
    current = None
    for line in proc.stdout.splitlines():
        match = SECTION_RE.match(line)
        if match:
            current = match.group(1)
            result.setdefault(current, [])
            continue
        match = INSTRUCTION_RE.match(line)
        if match and current is not None:
            try:
                raw = bytes.fromhex(match.group(2))
            except ValueError:
                continue
            result[current].append(
                Instruction(int(match.group(1), 16), raw,
                            match.group(3).strip()))
    return result


def disassemble_section_range(elf, section, start, stop):
    """Re-synchronise inside one section after skipping a jump table."""
    if start >= stop:
        return []
    args = ["-j", section.name,
            "--start-address=0x{:x}".format(start),
            "--stop-address=0x{:x}".format(stop)]
    result = disassemble(elf, args)
    return result.get(section.name, [])


def is_indirect_jump(instruction):
    return (instruction.mnemonic in ("jmp", "ljmp") and
            "*" in instruction.text)


def table_entries(elf, section, start, count, entry_size):
    offset = start - section.addr
    blob = section.data[offset:offset + count * entry_size]
    if len(blob) != count * entry_size:
        return None
    return [int.from_bytes(blob[i * entry_size:(i + 1) * entry_size],
                          "little")
            for i in range(count)]


def jump_table_after(elf, section, instructions, index):
    """Find (start, size) of the table following an indirect jump.

    The switch index is scaled by 1, 2 or 4 and bounded by the nearest
    preceding ``cmp $N``.  The table can have up to three padding bytes
    (``nop``/alignment fill), so try every even start in that window and
    keep the first whose entries are valid section offsets.  Compiler jump
    tables on this target contain 16-bit section offsets.
    """
    jump = instructions[index]
    bound = None
    entry_size = 2
    for previous in reversed(instructions[max(0, index - 24):index]):
        match = CMP_RE.match(previous.text)
        if match:
            bound = int(match.group(1), 0)
            break
    for previous in reversed(instructions[max(0, index - 8):index]):
        match = SHL_RE.match(previous.text)
        if match:
            entry_size = 1 << int(match.group(1), 16)
            break
    if bound is None:
        raise CheckError(
            "{}: cannot find the bound for the indirect jump at 0x{:x} "
            "({})".format(elf.path, jump.addr, jump.text))

    count = bound + 1
    size = count * entry_size
    section_end = section.addr + section.size
    start = jump.end
    if start % 2:
        start += 1
    for candidate in range(start, min(start + 8, section_end + 1), 2):
        if candidate + size > section_end:
            continue
        entries = table_entries(elf, section, candidate, count, entry_size)
        if entries is None:
            continue
        # Entries are offsets in the code segment.  A function's table can
        # point a few bytes past its own section (the next function in the
        # same segment), so accept a generous segment-sized range; padding
        # bytes such as the 0x89 0xf6 alignment fill decode as 0xf689 and
        # are still rejected.
        limit = max(0x1000, section.size * 4)
        if all(0 < entry < limit for entry in entries):
            return candidate, size
    raise CheckError(
        "{}: cannot locate the jump table after the indirect jump at 0x{:x}"
        .format(elf.path, jump.addr))


def immediate_of(instruction):
    match = re.search(r"\$((?:0x)?[0-9a-fA-F]+)", instruction.text)
    if not match:
        return None
    return int(match.group(1), 0)


def check(elf):
    disassembly = disassemble(elf)
    bad = []
    scanned = 0
    tables = 0
    for section in elf.executable_sections():
        instructions = list(disassembly.get(section.name, []))
        index = 0
        while index < len(instructions):
            instruction = instructions[index]
            scanned += 1
            if instruction.mnemonic in ("aad", "aam"):
                immediate = immediate_of(instruction)
                if immediate is None or immediate != 10:
                    bad.append((section, instruction, immediate))
            if is_indirect_jump(instruction):
                start, size = jump_table_after(elf, section, instructions,
                                               index)
                tables += 1
                end = start + size
                instructions = disassemble_section_range(
                    elf, section, end, section.addr + section.size)
                index = 0
                continue
            index += 1
    return scanned, tables, bad


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("elfs", nargs="+", help="WSC ELF image(s) to check")
    args = parser.parse_args(argv)

    try:
        total_scanned = 0
        total_tables = 0
        failures = 0
        for path in args.elfs:
            elf = Elf(path)
            scanned, tables, bad = check(elf)
            total_scanned += scanned
            total_tables += tables
            for section, instruction, immediate in bad:
                failures += 1
                immediate_text = ("no immediate" if immediate is None
                                  else "immediate {}".format(immediate))
                print("{}: {}: 0x{:x}: {} ({}), {}".format(
                    path, section.name, instruction.addr, instruction.text,
                    immediate_text, instruction.raw.hex()), file=sys.stderr)
            if bad:
                print("FAIL aad_check: {}: {} AAD/AAM with an immediate "
                      "other than 10".format(path, len(bad)), file=sys.stderr)
        if failures:
            return 1
        print("PASS aad_check: {} file(s), {} code instructions, {} jump "
              "table(s), 0 AAD/AAM with an immediate other than 10".format(
                  len(args.elfs), total_scanned, total_tables))
        return 0
    except (CheckError, OSError, ValueError) as exc:
        print("aad_check: {}".format(exc), file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
