#!/usr/bin/env python3
"""Seed the lift with the code addresses the exe stores as values.

The catalog (disasm32) finds functions by calls and prologues. Code the game
only reaches through pointers - callbacks put in variables, handler tables,
and the computed jumps of the game's script-like modules (`lea eax, [table]`
... `jmp eax`) - is missed, and a run then stops with "dispatch: no lifted
entry at 0x...". Every such pointer is a relocated value pointing into .text.

Seeded:
  * a pointer stored alone (mov/push imm32, a variable in .data);
  * the entries of a pointer table whose start the code refers to.
Not seeded:
  * MSVC switch tables (`jmp [reg*4 + table]`): run_lift follows those;
  * tables nothing refers to (dead code): each entry would cost a copy of
    the rest of its function.
A seed inside a known body costs a second, equivalent copy of that code.

    py -3 tools/seed_code_pointers.py      -> work/run_seeds.json

Pointers into .text that do not look like code (constant tables and strings
the code reads with mov eax, offset table) are not seeded.
"""
import json
import os
import re
import struct
import sys

import pefile
from capstone import CS_ARCH_X86, CS_MODE_32, Cs

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.environ.get('RALLY_EXE', os.path.join(ROOT, '_Game', 'RALLYD3D.EXE'))
CATALOG = os.path.join(ROOT, 'work', 'functions.json')
SEEDS = os.path.join(ROOT, 'work', 'run_seeds.json')

# found by runs: kept with their reasons
MANUAL = [
    (0x00477BE0, 'table entry called from 0x4787A0 (the catalog had 0x477BDF, inside an alignment lea)'),
    (0x0046D7CB, 'ret target inside 0x46D6B8: the ending returns there through the saved PR, twice'),
]


def main():
    if not os.path.exists(CATALOG):
        sys.exit('no catalog: run tools/catalog.py first')
    pe = pefile.PE(EXE)
    base = pe.OPTIONAL_HEADER.ImageBase
    text = pe.sections[0]
    cs = base + text.VirtualAddress
    ce = cs + text.Misc_VirtualSize
    code = text.get_data()[:text.Misc_VirtualSize]
    img = pe.get_memory_mapped_image()
    starts = {f['address'] for f in json.load(open(CATALOG))['functions']}

    rels = set()
    for blk in pe.DIRECTORY_ENTRY_BASERELOC:
        for e in blk.entries:
            if e.type == 3:
                rels.add(base + e.rva)

    def val(va):
        return struct.unpack_from('<I', img, va - base)[0]

    def is_code_ptr(va):
        return va in rels and cs <= val(va) < ce

    referenced = {val(r) for r in rels}

    # MSVC switches: jmp dword ptr [reg*4 + disp32]
    switch = set()
    for m in re.finditer(rb'\xff\x24[\x85\x8d\x95\x9d\xad\xb5\xbd]', code):
        disp = struct.unpack_from('<I', code, m.start() + 3)[0]
        if cs <= disp < ce and disp in rels:
            switch.add(disp)

    def imm_site(va):
        """A pointer used as a value: push/mov imm32 or lea, not a memory
        operand (fld [x], mov eax, [x] read data that lives in .text)."""
        if not (cs <= va < ce):
            return True                                 # in .data: a variable or table
        o = va - cs
        b = lambda k: code[o - k] if o - k >= 0 else -1
        if b(1) == 0x68 or 0xB8 <= b(1) <= 0xBF:      # push imm32 / mov r32, imm32
            return True
        if b(2) == 0xC7 and b(1) < 0x08:               # mov [reg], imm32
            return True
        if b(3) == 0xC7 and 0x40 <= b(2) < 0x48:       # mov [reg + d8], imm32
            return True
        if b(4) == 0xC7 and b(3) == 0x44 and b(2) == 0x24:   # mov [esp + d8], imm32
            return True
        if b(6) == 0xC7 and (b(5) == 0x05 or 0x80 <= b(5) < 0x88):   # mov [abs or reg + d32], imm32
            return True
        if b(7) == 0xC7 and b(6) == 0x84 and b(5) == 0x24:   # mov [esp + d32], imm32
            return True
        if b(2) == 0x8D and (b(1) & 0xC7) == 0x05:     # lea r32, [abs]
            return True
        return False

    md = Cs(CS_ARCH_X86, CS_MODE_32)
    odd = {'in', 'out', 'insb', 'insd', 'outsb', 'outsd', 'hlt', 'cli', 'sti', 'arpl', 'bound', 'les', 'lds',
           'into', 'aaa', 'aas', 'daa', 'das', 'aam', 'aad', 'salc', 'iretd', 'retf', 'lock', 'wait'}

    def looks_like_code(v):
        """Data tables in .text are pointed at too (mov eax, offset table):
        their bytes decode as nonsense - zero runs, I/O and BCD opcodes."""
        o = v - cs
        n = 0
        if all(code[o + k] == 0 for k in (1, 3, 5, 7)):      # a table of small 16-bit values
            return False
        for ins in md.disasm(code[o:o + 64], v):
            if ins.mnemonic in odd or ins.bytes[:2] == b'\x00\x00' or ins.mnemonic.startswith(('push', 'pop')) \
                    and ins.op_str in ('ss', 'ds', 'es', 'fs', 'gs', 'cs'):
                return False
            # add [eax], r8/r32: what small integers (00 xx 01 00) decode to
            if ins.bytes[0] in (0x00, 0x01) and (ins.bytes[1] & 0xC7) == 0x00:
                return False
            if ins.mnemonic in ('ret', 'jmp'):
                return True
            n += 1
            if n >= 10:
                return True
        return n >= 3

    seeds = {a: why for a, why in MANUAL}
    # Task pointers with bit 31 set (the task lists test it and call
    # ptr & 0x7FFFFFFF, 0x4EB3FC): mov eax, 0x8045C2E8 and the like. Reached
    # only that way, they were never lifted - the 1P vs 2P race's tasks
    # (0x45BC3B..0x45BCB9: "no lifted entry at 0x0045C2E8", then a crash).
    for r in sorted(rels):
        v = val(r)
        if v & 0x80000000 and cs <= (v & 0x7FFFFFFF) < ce:
            seeds.setdefault(v & 0x7FFFFFFF, 'task pointer with bit 31 set at 0x%X' % r)
    data = set()                        # pointers to data inside .text (constant tables)
    done = set()
    nlone = ntab = ndead = nswitch = 0
    for va in sorted(rels):
        if va in done or not is_code_ptr(va):
            continue
        run = [va]
        while True:
            if is_code_ptr(run[-1] + 4):
                run.append(run[-1] + 4)
                continue
            # a table may hold empty slots (zero dwords) between its entries
            gap = 1
            while gap <= 8 and val(run[-1] + 4 * gap) == 0:
                gap += 1
            if len(run) > 1 and gap > 1 and gap <= 8 and is_code_ptr(run[-1] + 4 * gap):
                run.append(run[-1] + 4 * gap)
                continue
            break
        done.update(run)
        if len(run) == 1 and not is_code_ptr(va - 4):
            v = val(va)
            if v not in starts and imm_site(va):
                if looks_like_code(v):
                    seeds.setdefault(v, 'code pointer at 0x%08X' % va)
                    nlone += 1
                else:
                    data.add(v)
            continue
        if va in switch:
            nswitch += 1
            continue
        # code indexes some tables from 1 or more (mov eax, [table - 4 + i*4]):
        # a pointer a little before the first entry, or into the table, counts
        if not any(r in referenced for r in range(va - 16, run[-1] + 4)):
            ndead += 1
            continue
        ntab += 1
        for e in run:
            v = val(e)
            if v in starts:
                continue
            if looks_like_code(v):                       # not a table of strings in .text
                seeds.setdefault(v, 'entry of the table at 0x%08X' % va)
            else:
                data.add(v)

    # Functions no constant points at: the script-like modules call some
    # through addresses kept in loaded data. They start right after the
    # previous function's ret and its padding (nop / int3).
    nafter = 0
    for m in re.finditer(rb'\xc3[\x90\xcc]*', code):
        a = cs + m.end()
        if a >= ce or a in starts or a in seeds or a in data:
            continue
        if m.end() - m.start() == 1 and (a & 3):
            continue                     # a bare ret mid-body: only aligned starts count
        if looks_like_code(a):
            seeds[a] = 'after a ret at 0x%08X' % (cs + m.start())
            nafter += 1
    print('[*] %d function starts found after ret + padding' % nafter)

    out = [{'address': a, 'why': seeds[a]} for a in sorted(seeds)]
    with open(SEEDS, 'w') as f:
        json.dump(out, f, indent=0)
    print('[*] %d lone pointers, %d referenced tables; skipped %d switch and %d unreferenced tables'
          % (nlone, ntab, nswitch, ndead))
    print('[*] %d seeds -> %s' % (len(out), SEEDS))
    print('[*] %d pointers to data inside .text (not seeded)' % len(data))


if __name__ == '__main__':
    main()
