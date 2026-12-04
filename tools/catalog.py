#!/usr/bin/env python3
"""Function catalog for RALLYD3D.EXE (pcrecomp disasm32, vendored).

    py -3 tools/catalog.py [--exe _Game/RALLYD3D.EXE]

Writes work/functions.json (the lifter's input) and work/func_starts.txt
(the Ghidra seeding list for tools/ghidra_decompile.bat). About 2 minutes.
"""
import argparse
import json
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DISASM = os.path.join(ROOT, 'third_party', 'pcrecomp', 'tools', 'disasm', 'disasm32.py')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--exe', default=os.environ.get('RALLY_EXE', os.path.join(ROOT, '_Game', 'RALLYD3D.EXE')))
    a = ap.parse_args()
    work = os.path.join(ROOT, 'work')
    os.makedirs(work, exist_ok=True)
    out = os.path.join(work, 'functions.json')
    subprocess.check_call([sys.executable, DISASM, a.exe, '-o', out])
    cat = json.load(open(out))
    starts = [f['address'] for f in cat['functions'] if f['entry_kind'] == 'start']
    with open(os.path.join(work, 'func_starts.txt'), 'w', newline='\n') as f:
        f.writelines('%08x\n' % s for s in starts)
    print('%d functions (%d starts) -> %s' % (len(cat['functions']), len(starts), out))


if __name__ == '__main__':
    main()
