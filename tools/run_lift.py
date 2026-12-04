#!/usr/bin/env python3
"""Sega Rally Championship (PC, Direct3D) lift driver.

    py -3 tools/run_lift.py            # whole program -> src/recomp/gen/
    py -3 tools/run_lift.py --exe path\\to\\RALLYD3D.EXE

Input: the user's own RALLYD3D.EXE (1997-10-31 Direct3D build, as patched by
the 2012 "Direct3D patch"; the copy with the _inmm.dll import rename lifts the
same, only .idata differs). Output: C for every function, generated on the
user's machine and never committed (docs/PUBLISHING in pcrecomp).

Memory model (same as the Daytona USA Deluxe port, which runs on the Vita):
  * The exe image is loaded at run time into g_image[] (src/runtime/image.c)
    and its base relocations applied. A guest pointer to data IS a host
    pointer, so the runtime's Win32/DirectX code takes the game's pointers
    as they are. Both hosts are 32-bit (Windows x86, PS Vita ARM).
  * A relocated immediate or displacement becomes IMG(va), a link-time
    constant into g_image - code addresses too, since the game keeps tables
    and strings inside .text and reads them. A plain number that only looks
    like an address (0x400000 is 64.0 in the game's 16.16 fixed point) stays a
    number: only bytes the PE relocates are rebased.
  * An indirect call or jump maps its target back to the original VA
    (rally_va) and resolves it through the dispatch table; any other value
    is a host function (an import or COM method shim) and is called directly.
    Switches compare RECOMP_JT(target), the VA, with their arms.
"""
import argparse
import filecmp
import hashlib
import re
import json
import os
import shutil
import struct
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PCRECOMP = os.path.join(ROOT, 'third_party', 'pcrecomp')
for d in ('lift', 'pe', 'disasm'):
    sys.path.insert(0, os.path.join(PCRECOMP, 'tools', d))

import pefile                                              # noqa: E402
from capstone import Cs, CS_ARCH_X86, CS_MODE_32          # noqa: E402
from capstone.x86 import X86_OP_IMM, X86_OP_MEM            # noqa: E402
from generate import (EXTENT_REACH, find_splits, true_extent,  # noqa: E402
                      linear_disassemble_function, lift_function_linear, write_chunk)
import lift32                                              # noqa: E402
from lift32 import Lifter                                  # noqa: E402

EXE_DEFAULT = os.path.join(ROOT, '_Game', 'RALLYD3D.EXE')
CATALOG = os.path.join(ROOT, 'work', 'functions.json')
OUT = os.path.join(ROOT, 'src', 'recomp', 'gen')
STATS = os.path.join(ROOT, 'work', 'lift_stats.json')

# The build this project supports: PE timestamp and the SHA-1 of .text.
EXE_STAMP = 0x345A4F17
TEXT_SHA1 = '94691780899727c8ef09bfbfcef292b370d94690'

IMAGE_BASE = 0x00400000

# Functions whose body is the host's instead of the lift. The host defines
# rally_hook_<name>(void); it runs with the lifted ABI (arguments at g_esp+4,
# returns in g_eax, pops its own return address like the lifted `ret`).
# src/runtime/hooks.c. docs/RECON.md explains each one.
HOOKS = {
    # The frame pacer: busy-waits on timeGetTime, and its adaptive frameskip
    # runs the game unthrottled whenever the skip level is above zero, which
    # on modern PCs (15.6 ms timer, fast GPU) gives bursts of double speed
    # and stutter. Replaced by a fixed 30 Hz step with a precise clock.
    0x005074A0: 'frame_pacer',
    # The course blocks to draw: the same list, more blocks ahead with a
    # longer draw distance (hooks.c).
    0x00456AE4: 'course_blocks',
}

# Hot functions rewritten in C that are reached by direct calls: sub_<va>
# calls rally_native_<name>(void) (same ABI as HOOKS), and the lift is still
# generated, as sub_<va>_lifted, for the C to fall back on (RALLY_NONATIVE=1)
# or to check itself against (RALLY_NATIVE_CHECK=1). src/runtime/native.c.
NATIVE = {
    0x00462980: 'quad_sprite',      # a VDP1 sprite -> 4 TL vertices (per quad)
    0x00463090: 'quad_flush',       # the quads -> SetRenderState + DrawPrimitive
    0x004D643A: 'sh_div',           # the course renderer's 64/32 fixed-point divide
    0x004D69D0: 'course_xform',     # the course renderer's vertex transform (per block)
}

# Lines of C added after one lifted instruction (port behaviour inside a
# function that otherwise stays lifted). {va: C code}
PATCHES = {
    # The course renderer (Saturn code, 0x4D29C4) draws the visible course
    # blocks nearest first until their polygons pass a budget: 1500 (0x5DC,
    # split over the two SH-2s) or 1664 (0x680, the one-CPU path). The
    # budget is what limits how far the scenery reaches; the port can raise
    # it (draw distance, port.c).
    0x004D2E4B: 'MEM32(IMG(0x005D8904u)) = rally_poly_budget(0x5DCu);',
    0x004D2922: 'MEM32(IMG(0x005D8904u)) = rally_poly_budget(0x680u);',
    # the course renderer's block count: the longer list (hooks.c course_blocks)
    0x0046CDE8: 'MEM32(IMG(0x005D8910u)) = rally_course_draw_count(MEM32(IMG(0x005D8910u)));',
    0x004C0055: 'MEM32(IMG(0x005D8910u)) = rally_course_draw_count(MEM32(IMG(0x005D8910u)));',
    0x004C6BFD: 'MEM32(IMG(0x005D8910u)) = rally_course_draw_count(MEM32(IMG(0x005D8910u)));',
    0x004EA37C: 'MEM32(IMG(0x005D8910u)) = rally_course_draw_count(MEM32(IMG(0x005D8910u)));',
    0x004EA5C2: 'MEM32(IMG(0x005D8910u)) = rally_course_draw_count(MEM32(IMG(0x005D8910u)));',
    # the two view blocks' windows in the command memory (start, end,
    # gouraud tables), laid out wider with a longer draw distance (hooks.c)
    0x004D1EC2: 'rally_cmd_window(0);',
    0x004D1EDE: 'rally_cmd_window(0);',
    0x004D1F3B: 'rally_cmd_window(1);',
    0x004D1F57: 'rally_cmd_window(1);',
    # the PC renderer's per-quad state array (0x98ECF0, 2048 entries before
    # the next table): a larger one, for the longer draw distance
    0x00463168: 'edi = (uint32_t)(uintptr_t)g_rally_quad_state;',
    0x00463343: 'edi = (uint32_t)(uintptr_t)g_rally_quad_state;',
    0x0046322E: 'MEM32(IMG(0x00BBB16Cu)) = (uint32_t)(uintptr_t)g_rally_quad_state;',
    0x00463398: 'MEM32(IMG(0x00BBB16Cu)) = (uint32_t)(uintptr_t)g_rally_quad_state;',
    0x00463468: 'MEM32(IMG(0x00BBB16Cu)) = (uint32_t)(uintptr_t)g_rally_quad_state;',
    0x00463C2D: 'MEM32(IMG(0x00BBB16Cu)) = (uint32_t)(uintptr_t)g_rally_quad_state;',
    0x0046408E: 'MEM32(IMG(0x00BBB16Cu)) = (uint32_t)(uintptr_t)g_rally_quad_state;',
    # The speed figure (0x48C340 and its 2-player / time variants) is worked
    # out in mph when the region setting (0x5A6B4C) is 1, km/h otherwise,
    # while Settings > Speed (0x849174, 1 km/h) only picks the unit's label:
    # a known bug of the PC version (km/h shown with mph figures). The
    # figure follows the label here.
    0x0048C38F: 'edx = MEM32(IMG(0x00849174u)) ? 0u : 1u;',
    0x0048C715: 'eax = MEM32(IMG(0x00849174u)) ? 0u : 1u;',
    0x0048C9E3: 'eax = MEM32(IMG(0x00849174u)) ? 0u : 1u;',
    # the depth sort's bucket, kept inside its tables (hooks.c)
    0x004D48FC: 'MEM32(IMG(0x005D8908u)) = rally_depth_bucket(MEM32(IMG(0x005D8908u)));',
    # ... and the far plane, raised for the course alone, back after it
    0x0046CE22: 'rally_course_drawn();',
    0x004C005F: 'rally_course_drawn();',
    0x004C6C07: 'rally_course_drawn();',
    0x004EA386: 'rally_course_drawn();',
    0x004EA5CC: 'rally_course_drawn();',
    # The ending's last state returns into 0x46D6B8 through its saved PR
    # (see rt_core.c rally_ra_active); when it ends (mode 72) the task
    # wrapper 0x4B3388 came back from 0x46D6B8 with two slots still on the
    # stack and popped its own return address into esi - the main loop's
    # PeekMessage pointer, called every frame after that. Its saved
    # registers are where its frame says (ebp - 0x14): the same esp on
    # every path that is right, repaired (and logged) where it is not.
    0x004B3391: 'if (esp != ebp - 0x14u) esp = rally_stack_repair(0x004B3396u, esp, ebp - 0x14u);',
    # CD track 16 is the game over jingle (the Saturn's CD): the PC version
    # plays a sound effect for it instead (0x45 / 10) and leaves the music
    # playing over it; the music stops, as the jingle stopped it
    # (0x41C9E0: the script's request, track in R2; 0x41C3F0: track in esi)
    0x0041C9E0: 'if (MEM32(IMG(0x005D8908u)) == 0x10u) rally_cd_jingle();',
    0x0041C3FD: 'rally_cd_jingle();',
}

# Address arithmetic the compiler folded into a plain constant, so the PE has
# no relocation for it: the image's displacement is added after the
# instruction loads it. {va of the instruction: (register, why)}
REBASE = {
    # tables loaded at 0xB32100 hold offsets biased by 0x02F2F000; the code
    # adds 0xB32100 - 0x02F2F000 = 0xFDC03100 to turn one into a pointer
    0x0042ECC0: ('eax', 'mov eax, 0xFDC03100: 0xB32100 minus the data bias'),
}
# The script modules' task handlers (called through 0xA53900 and the like)
# end when they leave R3 ([0x5D8904]) negative: `cmp [0x5D8904], 0; setge
# [0x5D8940]` after the call. Some leave whatever their callees put there -
# often an address, positive on the Saturn and the PC, negative on the Vita
# (its memory is above 0x80000000): the task ended at once and the next one,
# none, was called every frame (the practice's course selection locked up,
# its timer at 11). After each such setge, an address counts as positive
# (the Vita's game memory: 0x81000000..0xBFFFFFFF; RALLY_CODE_FLIP is 0 on
# the PC, where nothing changes).
for _va in (0x0040CE29, 0x0040CE68, 0x0040CEA7, 0x0042AF0E, 0x0042B8FA, 0x0042B97B, 0x0042BA09,
            0x0042BF50, 0x00468C48, 0x004929EB, 0x004B5850, 0x004B6F57, 0x004B76DF, 0x004C4216,
            0x004D97BB, 0x004DA022, 0x004FE07D):
    PATCHES[_va + 7] = ('{ uint32_t _r3 = MEM32(IMG(0x005D8904u)); '
                        'if (RALLY_CODE_FLIP && _r3 >= 0x80000000u && _r3 < 0xC0000000u) MEM8(IMG(0x005D8940u)) = 1; } '
                        '/* an address left in R3 is not a negative result */')
# The name entry's save (Saturn 0x06030940): the name goes into the record
# slots whose addresses are at [0xA53D70] / [0xA53D78] only when they test
# positive (`cmp [R5], 0; setg`: 0 = no record). On the Vita an address is
# negative: the name was never written and stayed "..." (the ranking).
for _va in (0x00470CEE, 0x00470D3C):
    PATCHES[_va + 7] = ('{ uint32_t _r5 = MEM32(IMG(0x005D890Cu)); '
                        'if (RALLY_CODE_FLIP && _r5 >= 0x80000000u && _r5 < 0xC0000000u) MEM8(IMG(0x005D8940u)) = 1; } '
                        '/* a record slot\'s address is positive */')
# C added just ahead of one lifted instruction's line (a branch, once its
# compare has set the flags). {va: C code}
PATCHES_BEFORE = {
    # The object models' vertex shading (0x4D6D2D, after the transform
    # 0x4D66F0) runs only when the model's lighting data pointer ([[R1] +
    # 0x10]) tests positive (`cmp eax, 0; jle`). On the Vita an address is
    # negative: the shading was skipped, each vertex's colour word kept the
    # transform's value, and the menus' 3D models (time attack's car and
    # course selection) came out in random colours, faces missing.
    0x004D6D39: 'if (RALLY_CODE_FLIP && eax >= 0x80000000u && eax < 0xC0000000u) _flag_a = 1;   /* an address is positive */',
}
# Debugging: RALLY_TRACE_AT=0x47EFF5,0x... logs the registers after each of
# those instructions (lift and build again).
for _a in filter(None, os.environ.get('RALLY_TRACE_AT', '').split(',')):
    _va = int(_a, 16)
    PATCHES[_va] = ('rt_log("T %%08X eax=%%08X ecx=%%08X edx=%%08X ebx=%%08X esp=%%08X esi=%%08X edi=%%08X '
                    '[esp]=%%08X %%08X %%08X %%08X %%08X\\n", 0x%08Xu, eax, ecx, edx, ebx, esp, esi, edi, '
                    'MEM32(esp), MEM32(esp + 4), MEM32(esp + 8), MEM32(esp + 12), MEM32(esp + 16));' % _va)
for _va, (_reg, _why) in REBASE.items():
    PATCHES[_va] = '%s += (uint32_t)(uintptr_t)g_image - RALLY_IMAGE_BASE; /* rebased: %s */' % (_reg, _why)


class RallyLifter(Lifter):
    """lift32 with the relocated-image model (see the module docstring)."""

    def __init__(self, relocs, code_lo, code_hi, img_hi, **kw):
        super().__init__(**kw)
        self.relocs = relocs            # set of VAs holding a relocated dword
        self.code_lo, self.code_hi, self.img_hi = code_lo, code_hi, img_hi
        self._rel_vals = ()

    def lift_instruction(self, insn):
        a, n = insn.address, insn.size
        self._rel_vals = tuple(struct.unpack_from('<I', insn.bytes, loc - a)[0]
                               for loc in range(a, a + n - 3) if loc in self.relocs)
        try:
            return super().lift_instruction(insn)
        finally:
            self._rel_vals = ()

    def _is_code(self, v):
        return self.code_lo <= v < self.code_hi

    def _fmt_read(self, op):
        if op.type == X86_OP_IMM and not self._patched_imm:
            v = op.imm & 0xFFFFFFFF
            if v in self._rel_vals and IMAGE_BASE <= v < self.img_hi:
                return ('IMGC(0x%08Xu)' if self._is_code(v) else 'IMG(0x%08Xu)') % v
        return super()._fmt_read(op)

    def _fmt_mem_addr(self, mem):
        s = super()._fmt_mem_addr(mem)
        d = mem.disp & 0xFFFFFFFF
        if d in self._rel_vals and IMAGE_BASE <= d < self.img_hi:
            for h in ('0x%X' % d, '0x%x' % d):
                if h in s:
                    return s.replace(h, ('IMGC(0x%08Xu)' if self._is_code(d) else 'IMG(0x%08Xu)') % d, 1)
        return s


PUSH_RET = re.compile(
    r'PUSH32\(esp, (?P<x>[^;]+)\); (?P<c1>/\* 0x[0-9A-F]{8}: push [^*]*\*/)\n'
    r'(?P<ind>[ \t]*)RECOMP_FLAGS_OUT\(\); esp \+= 4; \{ RECOMP_REGS_OUT\(\); return; \} '
    r'(?P<c2>/\* 0x[0-9A-F]{8}: ret  \*/)')


def push_ret_as_jump(body):
    """`push x; ret` is a jump to x (the game's script modules call that way,
    with the arguments pushed before). Lifted literally, `ret` would return
    to the caller instead."""
    return PUSH_RET.sub(lambda m: 'RECOMP_ITAIL(%s); { RECOMP_REGS_OUT(); return; } %s %s'
                        % (m.group('x'), m.group('c1'), m.group('c2')), body)


# Returns. lift32 pushes a dummy return address and lifts `ret` as a C
# return. The game's script-like modules (another compiler: registers kept
# in memory at 0x5D88F8..0x5D894C, computed jumps, data inside .text) also
# return further up: `add esp, 4; pop [0x5D893C]; ret` drops a frame and
# returns to the caller's caller. So every call pushes its real return
# address (the host address of the next instruction, like any code pointer),
# each function keeps the one it was entered with, and a `ret` popping
# another one starts an unwind: frames return until the one whose call that
# address follows (RALLY_CALL / RALLY_RET_CHECK, src/runtime/rally_config.h).
RA_ENTER = re.compile(r'(RECOMP_ENTER\(0x[0-9A-F]{8}u\);)')
RA_RET = re.compile(r'RECOMP_FLAGS_OUT\(\); esp \+= (\d+); \{ RECOMP_REGS_OUT\(\); return; \} /\* 0x[0-9A-F]{8}: ret')
RA_CALL = re.compile(r'RECOMP_CALL\((sub_[0-9A-F]{8})\); /\* 0x([0-9A-F]{8}):')
RA_ICALL = re.compile(r'RECOMP_ICALL\((.*?)\); /\* 0x([0-9A-F]{8}):')


# A computed jump into another function (the `_ljump` default) keeps the
# jumping function's return address: the script modules jump with a saved
# return address pushed on top (`push [0x5D893C]` ... `jmp eax` into a leaf
# that ends in a plain `ret`), which on the x86 returns to that address, up
# the stack. Taking the top of the stack as its own return address, the
# target's `ret` looked normal and returned to the jumping function: one
# frame short, and the game ended after the championship's credits.
RA_JTAIL = 'default: RECOMP_ITAIL(_itail_tgt);'


def real_returns(body, insn_end):
    body = RA_ENTER.sub(lambda m: m.group(1) + ' uint32_t _ra = g_tail_ra ? g_tail_ra : MEM32(esp); g_tail_ra = 0;',
                        body, count=1)
    body = body.replace(RA_JTAIL, 'default: g_tail_ra = _ra; RECOMP_ITAIL(_itail_tgt); g_tail_ra = 0;')
    body = RA_RET.sub(lambda m: 'RALLY_RET_CHECK_N(%du) ' % (int(m.group(1)) - 4) + m.group(0), body)
    body = RA_CALL.sub(lambda m: 'RALLY_CALL(%s, IMGC(0x%08Xu)); /* 0x%s:'
                       % (m.group(1), insn_end(int(m.group(2), 16)), m.group(2)), body)
    return RA_ICALL.sub(lambda m: 'RALLY_ICALL(%s, IMGC(0x%08Xu)); /* 0x%s:'
                        % (m.group(1), insn_end(int(m.group(2), 16)), m.group(2)), body)


def apply_patches(body, patches, before=None):
    """Add each patch's C after the line that lifts its instruction (and each
    of `before`'s ahead of that line: a branch, after its compare's flags)."""
    for va, c in patches.items():
        tag = '/* 0x%08X:' % va
        k = body.find(tag)
        if k != -1:
            e = body.index('\n', k)
            body = body[:e + 1] + '    ' + c + '\n' + body[e + 1:]
    for va, c in (before or {}).items():
        tag = '/* 0x%08X:' % va
        k = body.find(tag)
        if k != -1:
            s = body.rindex('\n', 0, k) + 1
            body = body[:s] + '    ' + c + '\n' + body[s:]
    return body


def sync_dir(src, dst):
    """Move src's files over dst's where they differ, drop dst's stale
    generated files, remove src. Returns how many files changed, so a rebuild
    after a one-line change compiles one file."""
    os.makedirs(dst, exist_ok=True)
    changed = 0
    keep = set(os.listdir(src))
    for fn in os.listdir(dst):
        if fn not in keep:
            os.remove(os.path.join(dst, fn))
    for fn in keep:
        new, old = os.path.join(src, fn), os.path.join(dst, fn)
        if os.path.exists(old) and filecmp.cmp(new, old, shallow=False):
            continue
        os.replace(new, old)
        changed += 1
    shutil.rmtree(src)
    return changed


def check_exe(pe, path):
    stamp = pe.FILE_HEADER.TimeDateStamp
    text = [s for s in pe.sections if s.Name.rstrip(b'\0') == b'.text'][0]
    sha = hashlib.sha1(text.get_data()).hexdigest()
    if stamp != EXE_STAMP or sha != TEXT_SHA1:
        sys.exit('%s is not the supported RALLYD3D.EXE (timestamp 0x%08X, .text %s); '
                 'expected 0x%08X / %s (docs/RECON.md)' % (path, stamp, sha[:12], EXE_STAMP, TEXT_SHA1[:12]))
    return text


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--exe', default=os.environ.get('RALLY_EXE', EXE_DEFAULT))
    ap.add_argument('--catalog', default=CATALOG)
    ap.add_argument('--out', default=OUT)
    ap.add_argument('--split', type=int, default=20000,
                    help='lines of C per generated file (even sizes keep a parallel build short)')
    ap.add_argument('--seeds', default=os.path.join(ROOT, 'work', 'run_seeds.json'),
                    help='extra entries found by runs (seed_from_log.py JSON)')
    args = ap.parse_args()
    if not os.path.exists(args.catalog):
        sys.exit('no catalog at %s: run tools/catalog.py first' % args.catalog)

    pe = pefile.PE(args.exe)
    text = check_exe(pe, args.exe)
    cs = IMAGE_BASE + text.VirtualAddress
    ce = cs + text.Misc_VirtualSize
    img_hi = IMAGE_BASE + pe.OPTIONAL_HEADER.SizeOfImage
    code = text.get_data()[:text.Misc_VirtualSize]
    relocs = set()
    for blk in pe.DIRECTORY_ENTRY_BASERELOC:
        for e in blk.entries:
            if e.type == 3:
                relocs.add(IMAGE_BASE + e.rva)
    print('[*] code 0x%08X-0x%08X, image to 0x%08X, %d relocations' % (cs, ce, img_hi, len(relocs)))


    cat = json.load(open(args.catalog))
    byaddr = {f['address']: f for f in cat['functions'] if cs <= f['address'] < ce}
    want = set()
    if os.path.exists(args.seeds):
        want = {e['address'] for e in json.load(open(args.seeds))
                if cs <= e['address'] < ce and e['address'] not in byaddr}
    known = sorted(set(byaddr) | want)
    nxt = {a: (known[i + 1] if i + 1 < len(known) else ce) for i, a in enumerate(known)}
    for a in want:
        byaddr[a] = {'address': a, 'end': min(nxt[a], a + 0x100), 'calls_to': [], 'entry_kind': 'start'}
    print('[*] catalog: %d entries (+%d from runs)' % (len(byaddr), len(want)))

    final_out = args.out
    out = final_out + '.new'
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)

    md = Cs(CS_ARCH_X86, CS_MODE_32)
    md.detail = True
    lifter = RallyLifter(relocs, cs, ce, img_hi, iat_map={}, lifted=set(byaddr),
                         precise_carry=True, precise_sbb=True)

    entries, chunk, idx, errors, dirty = [], [], 0, 0, 0
    ordered = sorted(byaddr)
    starts = {a for a in ordered if byaddr[a].get('entry_kind') != 'alias'}
    splits = find_splits(md, code, cs, ce, starts)
    starts -= splits
    def insn_end(va):
        for ins in md.disasm(code[va - cs:va - cs + 16], va):
            return va + ins.size
        return va + 5
    print('[*] split entries: %d' % len(splits))
    t0 = time.time()

    chunk_lines = 0

    def flush(force=False):
        nonlocal chunk, idx, chunk_lines
        if chunk and (force or chunk_lines >= args.split):
            write_chunk(out, idx, chunk)
            idx += 1
            chunk = []
            chunk_lines = 0

    def lift_one(addr, name, end, reached):
        nonlocal errors, chunk_lines
        if addr in HOOKS:
            chunk.append(('extern void rally_hook_%s(void);\n'
                          'void %s(void) { rally_hook_%s(); }\n' % (HOOKS[addr], name, HOOKS[addr]), addr, name))
            entries.append((addr, name))
            return
        if addr in NATIVE:
            chunk.append(('extern void rally_native_%s(void);\n'
                          'void %s(void) { rally_native_%s(); }\n' % (NATIVE[addr], name, NATIVE[addr]), addr, name))
            entries.append((addr, name))
            name = name + '_lifted'   # the lift below, under its own name (not in the dispatch table)
        try:
            lo = min(reached) if reached else addr
            insns, leaders = (linear_disassemble_function(md, code, cs, lo, end, reached=reached)
                              if end > addr else ([], None))
            if leaders is not None:
                leaders.add(addr)
            body = (lift_function_linear(lifter, name, insns, leaders, addr) if insns
                    else 'void %s(void) { }\n' % name)
            body = apply_patches(body, {va: c for va, c in PATCHES.items() if reached and va in reached},
                                 {va: c for va, c in PATCHES_BEFORE.items() if reached and va in reached})
            body = push_ret_as_jump(body)
            body = real_returns(body, insn_end)
        except Exception as e:                      # noqa: BLE001 -- counted, not hidden
            body = '/* ERROR %s: %s */\nvoid %s(void) { RECOMP_NOT_LIFTED(0x%08Xu); }\n' % (name, e, name, addr)
            errors += 1
        chunk.append((body, addr, name))
        chunk_lines += body.count('\n')
        if addr not in NATIVE:
            entries.append((addr, name))
        flush()

    todo, added = sorted(byaddr), 0
    while todo:
        outside = set()
        for k, addr in enumerate(todo):
            name = 'sub_%08X' % addr
            reached, behind, called = set(), set(), set()
            end, clean = true_extent(md, code, cs, addr, min(addr + EXTENT_REACH, ce), starts,
                                     reached=reached, behind=behind, called=called)
            outside |= {t for t in behind if t not in reached} | called
            dirty += not clean
            lift_one(addr, name, end, reached)
            if k % 500 == 0:
                print('[*]   %d/%d (%d errors, %.0fs)' % (k, len(todo), errors, time.time() - t0), flush=True)
        todo = sorted(t for t in outside if cs <= t < ce and t not in byaddr)
        for t in todo:
            byaddr[t] = {'address': t, 'end': ce, 'calls_to': [], 'entry_kind': 'start'}
        added += len(todo)
    flush(force=True)
    print('[*] branch/call targets outside the catalog, added: %d' % added)

    with open(os.path.join(out, 'recomp_funcs.h'), 'w', newline='\n') as f:
        f.write('/* RALLYD3D.EXE - generated by tools/run_lift.py, do not edit */\n#pragma once\n'
                '#include <stdint.h>\n\n'
                'void recomp_not_lifted(uint32_t va);\n'
                '#define RECOMP_NOT_LIFTED(va) recomp_not_lifted(va)\n\n')
        for a, n in entries:
            f.write('void %s(void);\n' % n)
    with open(os.path.join(out, 'recomp_dispatch.c'), 'w', newline='\n') as f:
        f.write('/* RALLYD3D.EXE - generated by tools/run_lift.py, do not edit */\n'
                '#include "recomp_types.h"\n#include "recomp_funcs.h"\n\n'
                'const recomp_dispatch_entry_t recomp_dispatch_table[] = {\n')
        for a, n in sorted(entries):
            f.write('    { 0x%08Xu, %s },\n' % (a, n))
        entry = IMAGE_BASE + pe.OPTIONAL_HEADER.AddressOfEntryPoint
        f.write('};\nconst uint32_t recomp_dispatch_count = %d;\n'
                'const uint32_t rally_entry_va = 0x%08Xu;\n' % (len(entries), entry))
    with open(os.path.join(out, 'recomp_target.h'), 'w', newline='\n') as f:
        f.write('/* generated by tools/run_lift.py: the binary this build runs */\n#pragma once\n')
        f.write('#define RALLY_EXE_STAMP 0x%08Xu\n' % EXE_STAMP)
        f.write('#define RALLY_CODE_LO 0x%08Xu\n#define RALLY_CODE_HI 0x%08Xu\n' % (cs, ce))
        f.write('#define RALLY_IMAGE_SIZE 0x%08Xu\n' % (img_hi - IMAGE_BASE))

    lines = sum(sum(1 for _ in open(os.path.join(out, fn), encoding='utf-8', errors='replace'))
                for fn in os.listdir(out))
    stats = {'lifted': len(entries), 'errors': errors, 'no_terminator': dirty, 'files': idx, 'lines': lines}
    os.makedirs(os.path.dirname(STATS), exist_ok=True)
    json.dump(stats, open(STATS, 'w'), indent=1)
    changed = sync_dir(out, final_out)
    print('=' * 60)
    print('  lifted %d   errors %d   no terminator %d' % (len(entries), errors, dirty))
    print('  %s lines of C in %d files, %.1fs; %d changed' % (format(lines, ','), idx, time.time() - t0, changed))
    print('=' * 60)


if __name__ == '__main__':
    main()
