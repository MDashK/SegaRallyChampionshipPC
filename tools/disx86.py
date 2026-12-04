#!/usr/bin/env python3
"""Disassemble a range of RALLYD3D.EXE, annotating imports and known strings.

    python tools/dis.py 0x4bb390 [count=60]
    python tools/dis.py 0x4bb390 --to 0x4bb510
"""
import os
import struct
import sys

import capstone
import pefile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.environ.get('RALLY_EXE', os.path.join(ROOT, '_Game', 'RALLYD3D.EXE'))

pe = pefile.PE(EXE)
BASE = pe.OPTIONAL_HEADER.ImageBase
IAT = {}
for d in getattr(pe, 'DIRECTORY_ENTRY_IMPORT', []):
    for imp in d.imports:
        name = imp.name.decode() if imp.name else '#%d' % imp.ordinal
        IAT[imp.address] = '%s!%s' % (d.dll.decode(), name)


def rd(va, n):
    return pe.get_data(va - BASE, n)


def cstr(va):
    try:
        b = rd(va, 64)
    except Exception:
        return None
    z = b.find(b'\0')
    if z < 3:
        return None
    s = b[:z]
    if all(32 <= c < 127 for c in s):
        return s.decode()
    return None


def annotate(i):
    notes = []
    for op in i.operands:
        v = None
        if op.type == capstone.x86.X86_OP_MEM and op.mem.base == 0 and op.mem.index == 0:
            v = op.mem.disp & 0xffffffff
            if v in IAT:
                notes.append(IAT[v])
                continue
        elif op.type == capstone.x86.X86_OP_IMM:
            v = op.imm & 0xffffffff
        if v and BASE <= v < BASE + pe.OPTIONAL_HEADER.SizeOfImage:
            s = cstr(v)
            if s:
                notes.append(repr(s))
    return ('  ; ' + ', '.join(notes)) if notes else ''


def main():
    start = int(sys.argv[1], 16)
    count, stop = 60, None
    if len(sys.argv) > 2:
        if sys.argv[2] == '--to':
            stop = int(sys.argv[3], 16)
            count = 100000
        else:
            count = int(sys.argv[2])
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
    md.detail = True
    n = 0
    size = (stop - start) if stop else count * 15
    for i in md.disasm(rd(start, size), start):
        if stop and i.address >= stop:
            break
        print('%08x: %-24s %s %s%s' % (i.address, i.bytes.hex(), i.mnemonic, i.op_str, annotate(i)))
        n += 1
        if n >= count:
            break


if __name__ == '__main__':
    main()
