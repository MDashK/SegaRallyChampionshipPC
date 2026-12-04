#!/usr/bin/env python3
"""Print functions from the Ghidra DecompileAll output, re-indented.

    python tools/showfn.py FUN_004186a0 [4186a0 ...]
    python tools/showfn.py --grep imeGetTime      # functions mentioning a pattern

Reads analysis/out/rally_decomp.c (made by tools/ghidra_decompile.bat).
That file is derived from the game binary and is never committed.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, 'analysis', 'out', 'rally_decomp.c')
BS = chr(92)


def load():
    text = open(SRC, encoding='utf-8', errors='replace').read()
    funcs = {}
    for chunk in text.split('/* ==== ')[1:]:
        m = re.match(r'(\S+) @ ([0-9a-fA-F]+)', chunk)
        if m:
            body = chunk.split('\n', 1)[1] if '\n' in chunk else ''
            funcs.setdefault(m.group(1), body)
            funcs.setdefault('FUN_%08x' % int(m.group(2), 16), body)
    return funcs


def pretty(code):
    out, depth, line, paren, in_str = [], 0, '', 0, None
    i = 0
    while i < len(code):
        c = code[i]
        if in_str:
            line += c
            if c == BS and i + 1 < len(code):
                line += code[i + 1]
                i += 1
            elif c == in_str:
                in_str = None
        elif c in '"\'':
            in_str = c
            line += c
        elif c == '(':
            paren += 1
            line += c
        elif c == ')':
            paren -= 1
            line += c
        elif c == '{':
            out.append('    ' * depth + line.strip() + ' {')
            line = ''
            depth += 1
        elif c == '}':
            if line.strip():
                out.append('    ' * depth + line.strip())
            line = ''
            depth = max(0, depth - 1)
            out.append('    ' * depth + '}')
        elif c == ';' and paren <= 0:
            out.append('    ' * depth + (line + ';').strip())
            line = ''
        else:
            line += c
        i += 1
    if line.strip():
        out.append(line.strip())
    return '\n'.join(out)


def main():
    funcs = load()
    if len(sys.argv) >= 3 and sys.argv[1] == '--grep':
        pat = re.compile(sys.argv[2])
        for name, code in sorted(funcs.items()):
            n = len(pat.findall(code))
            if n:
                print('%-14s %3d hits %6d chars' % (name, n, len(code)))
        return
    for name in sys.argv[1:]:
        if not (name.startswith('FUN_') or name == 'entry'):
            name = 'FUN_%08x' % int(name, 16)
        print('// ' + '=' * 70)
        print(funcs.get(name, '/* %s not found */' % name))


if __name__ == '__main__':
    main()
