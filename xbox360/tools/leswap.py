#!/usr/bin/env python3
"""leswap.py - make compiled C keep its memory in little-endian order on the
big-endian Xbox 360 (PowerPC).

The recompiled game, its DDSE.dll, the lifted 3D engine and the port's
runtime treat memory as the original x86 did: a 32-bit value written as four
bytes, read back byte by byte, files loaded straight into structures.  Rather
than rewrite that C, it is compiled to LLVM IR and this pass

  * turns every 16/32/64-bit, float, double and pointer load and store into a
    byte-reversed one (llvm.bswap; PowerPC folds them into lhbrx/lwbrx/ldbrx
    and sthbrx/stwbrx/stdbrx);
  * byte-swaps integer and float constants in static data, and swaps the
    pointers in static data once at start-up (a generated constructor: a
    pointer constant cannot be swapped at compile time);
  * leaves functions with variable arguments alone (va_arg reads the native
    argument area) - they must only forward their va_list.

Code compiled this way (the "little-endian world") talks to native code (the
360 platform layer, D3D9, XAudio2, XInput, picolibc) only through interfaces
that convert explicitly; see xbox360/README.md.

    python leswap.py in.ll out.ll      (exit status 1 + message on IR it cannot handle)
"""
import re, struct, sys

# ---------------------------------------------------------------- types --
class T:
    def __init__(self, kind, size, align, elems=None, n=0, elem=None, packed=False):
        self.kind, self.size, self.align = kind, size, align
        self.elems, self.n, self.elem, self.packed = elems, n, elem, packed
        self.offsets = []

SCALAR = {'i1': (1, 1), 'i8': (1, 1), 'i16': (2, 2), 'i32': (4, 4), 'i64': (8, 8),
          'float': (4, 4), 'double': (8, 8), 'ptr': (4, 4)}
NAMED = {}          # %struct.x -> textual body (parsed lazily)
NAMED_T = {}


class P:
    """a tiny recursive-descent parser over one string"""
    def __init__(self, s, i=0):
        self.s, self.i = s, i

    def ws(self):
        while self.i < len(self.s) and self.s[self.i] in ' \t':
            self.i += 1

    def peek(self, k):
        self.ws()
        return self.s.startswith(k, self.i)

    def eat(self, k):
        self.ws()
        if not self.s.startswith(k, self.i):
            raise ValueError('expected %r at %r' % (k, self.s[self.i:self.i + 60]))
        self.i += len(k)

    def word(self):
        self.ws()
        m = re.compile(r'[%@]?(?:"[^"]*"|[\w.$\-]+)').match(self.s, self.i)
        if not m:
            raise ValueError('word at %r' % self.s[self.i:self.i + 60])
        self.i = m.end()
        return m.group(0)


def parse_type(p):
    p.ws()
    if p.peek('<{'):
        p.eat('<{'); el = [] if p.peek('}>') else type_list(p, '}>'); p.eat('}>')
        return struct_t(el, True)
    if p.peek('{'):
        p.eat('{'); el = [] if p.peek('}') else type_list(p, '}'); p.eat('}')
        return struct_t(el, False)
    if p.peek('['):
        p.eat('['); n = int(p.word()); p.eat('x'); e = parse_type(p); p.eat(']')
        t = T('array', e.size * n, e.align, n=n, elem=e)
        return t
    if p.peek('<'):
        raise ValueError('vector type in static data')
    w = p.word()
    if w.startswith('%'):
        return named(w)
    if w in SCALAR:
        sz, al = SCALAR[w]
        return T(w, sz, al)
    raise ValueError('type %r' % w)


def type_list(p, end):
    el = [parse_type(p)]
    while p.peek(','):
        p.eat(','); el.append(parse_type(p))
    return el


def struct_t(el, packed):
    off, al = 0, 1
    offs = []
    for e in el:
        a = 1 if packed else e.align
        off = (off + a - 1) // a * a
        offs.append(off)
        off += e.size
        al = max(al, a)
    if not packed:
        off = (off + al - 1) // al * al
    t = T('struct', off, 1 if packed else al, elems=el, packed=packed)
    t.offsets = offs
    return t


def named(name):
    if name not in NAMED_T:
        body = NAMED[name]
        if body == 'opaque':
            raise ValueError('opaque type %s in static data' % name)
        NAMED_T[name] = parse_type(P(body))
    return NAMED_T[name]


# ------------------------------------------------- constants (static data) --
def bswap_int(v, bits):
    v &= (1 << bits) - 1
    return int.from_bytes(v.to_bytes(bits // 8, 'little'), 'big')


def signed(v, bits):
    return v - (1 << bits) if v >= 1 << (bits - 1) else v


def float_bits(text, ty):
    if text.startswith('f0x'):                # the float's exact bits
        return int(text[3:], 16)
    if text.startswith('0x'):
        d = struct.unpack('>d', bytes.fromhex(text[2:].rjust(16, '0')))[0]
    else:
        d = float(text)
    if ty == 'float':
        return struct.unpack('>I', struct.pack('>f', d))[0]
    return struct.unpack('>Q', struct.pack('>d', d))[0]


def const_value(p):
    """the raw text of one constant value (balanced brackets), for skipping"""
    p.ws()
    start = p.i
    depth = 0
    s = p.s
    while p.i < len(s):
        c = s[p.i]
        if c == '"':
            j = s.index('"', p.i + 1)
            p.i = j + 1
            continue
        if c in '([{<':
            depth += 1
        elif c in ')]}>':
            if depth == 0:
                break
            depth -= 1
        elif c == ',' and depth == 0:
            break
        p.i += 1
    return s[start:p.i].strip()


def convert(p, t, base, ptr_offs):
    """parse one typed constant of type t at byte offset base; returns the new
    text (integers / floats swapped) and records pointer field offsets"""
    p.ws()
    if p.peek('zeroinitializer') or p.peek('undef') or p.peek('poison'):
        return p.word()
    k = t.kind
    if k in ('i1', 'i8'):
        return const_value(p)
    if k in ('i16', 'i32', 'i64'):
        v = const_value(p)
        bits = int(k[1:])
        if re.fullmatch(r'-?\d+', v):
            return str(signed(bswap_int(int(v), bits), bits))
        if v in ('true', 'false'):
            return v
        # an address stored in an integer (ptrtoint ...): swapped at start-up
        if bits != 32:
            raise ValueError('non-constant %s in static data: %s' % (k, v))
        ptr_offs.append(base)
        return v
    if k in ('float', 'double'):
        v = const_value(p)
        bits = float_bits(v, k)
        sw = bswap_int(bits, 32 if k == 'float' else 64)
        if k == 'float':
            return 'f0x%08X' % sw                 # exact bits (any pattern, NaNs included)
            f = struct.unpack('>f', struct.pack('>I', sw))[0]
            if f != f:                        # NaN: not exactly representable as a literal
                raise ValueError('float %s swaps to a NaN pattern' % v)
            d = struct.unpack('>Q', struct.pack('>d', f))[0]
            return '0x%016X' % d
        return '0x%016X' % sw
    if k == 'ptr':
        v = const_value(p)
        if v != 'null':
            ptr_offs.append(base)
        return v
    if k == 'array':
        if p.peek('c"'):                      # bytes: unchanged unless elements are wider
            v = const_value(p)
            if t.elem.size != 1:
                raise ValueError('c-string for a wide array')
            return v
        p.eat('[')
        out = []
        for idx in range(t.n):
            if idx:
                p.eat(',')
            ety = parse_type(p)
            out.append(type_text(p, ety) + ' ' + convert(p, ety, base + idx * t.elem.size, ptr_offs))
        p.eat(']')
        return '[' + ', '.join(out) + ']'
    if k == 'struct':
        op, cl = ('<{', '}>') if t.packed else ('{', '}')
        p.eat(op)
        out = []
        for idx, (et, off) in enumerate(zip(t.elems, t.offsets)):
            if idx:
                p.eat(',')
            ety = parse_type(p)
            out.append(type_text(p, ety) + ' ' + convert(p, ety, base + off, ptr_offs))
        p.eat(cl)
        return op + ' ' + ', '.join(out) + ' ' + cl
    raise ValueError('constant of type %s' % k)


def type_text(p, t):
    return p.s[p._tstart:p._tend] if False else p.last_type


_orig_parse_type = parse_type
def parse_type(p):                            # remember the text of the last type parsed
    p.ws()
    s0 = p.i
    t = _orig_parse_type(p)
    p.last_type = p.s[s0:p.i].strip()
    return t


GLOBAL = re.compile(r'^(@[\w.$\-"]+) = (.*?)\b(global|constant) (.*)$')


def convert_global(line):
    m = GLOBAL.match(line)
    if not m:
        return line, None
    name, pre, kw, rest = m.groups()
    if 'external' in pre.split() or 'extern_weak' in pre.split():
        return line, None
    p = P(rest)
    t = parse_type(p)
    ttext = p.last_type
    p.ws()
    if p.i >= len(rest) or rest[p.i] == ',':        # declaration without initialiser
        return line, None
    offs = []
    init = convert(p, t, 0, offs)
    tail = rest[p.i:]
    if offs and kw == 'constant':
        kw = 'global'                         # written at start-up
    return '%s = %s%s %s %s%s' % (name, pre, kw, ttext, init, tail), (name, offs) if offs else None


# ------------------------------------------------------ loads and stores --
INT = {'i16', 'i32', 'i64'}
FLT = {'float': 'i32', 'double': 'i64'}
ctr = [0]


def tmp(base):
    ctr[0] += 1
    return '%%_le%d_%s' % (ctr[0], base)


def split_top(s):
    """split at commas outside (), [], {}, <> and quotes"""
    parts, depth, cur, i = [], 0, [], 0
    while i < len(s):
        c = s[i]
        if c == '"':
            j = s.index('"', i + 1)
            cur.append(s[i:j + 1]); i = j + 1
            continue
        if c in '([{<':
            depth += 1
        elif c in ')]}>':
            depth -= 1
        if c == ',' and depth == 0:
            parts.append(''.join(cur).strip()); cur = []
        else:
            cur.append(c)
        i += 1
    parts.append(''.join(cur).strip())
    return parts


LOAD_HEAD = re.compile(r'^(\s*)(%[\w.\-]+) = load (.*)$')
STORE_HEAD = re.compile(r'^(\s*)store (.*)$')
UNSUPPORTED = re.compile(r'\b(atomicrmw|cmpxchg)\b')


def strip_flags(rest):
    atom = vol = ''
    while True:
        if rest.startswith('atomic '):
            atom, rest = 'atomic ', rest[7:]
        elif rest.startswith('volatile '):
            vol, rest = 'volatile ', rest[9:]
        else:
            return atom, vol, rest


def parse_load(l):
    m = LOAD_HEAD.match(l)
    if not m:
        return None
    ind, dst, rest = m.groups()
    atom, vol, rest = strip_flags(rest)
    parts = split_top(rest)
    ty = parts[0]
    if not parts[1].startswith('ptr '):
        raise ValueError('load from a non-ptr operand: ' + l.strip())
    return ind, dst, atom, vol, ty, parts[1][4:].strip(), parts[2:]


def parse_store(l):
    m = STORE_HEAD.match(l)
    if not m:
        return None
    ind, rest = m.groups()
    atom, vol, rest = strip_flags(rest)
    parts = split_top(rest)
    tv = parts[0]
    sp = tv.find(' ')
    if tv.startswith('<') and not tv.startswith('<{'):
        raise ValueError('vector store: ' + l.strip())
    if tv[0] in '{[%' or tv.startswith('<{'):          # aggregate: copied as bytes
        return ind, atom, vol, '{aggregate}', tv, parts[1][4:].strip(), parts[2:]
    ty, val = tv[:sp], tv[sp + 1:].strip()
    if not parts[1].startswith('ptr '):
        raise ValueError('store to a non-ptr operand: ' + l.strip())
    return ind, atom, vol, ty, val, parts[1][4:].strip(), parts[2:]


def tail_text(extra):
    return ''.join(', ' + e for e in extra)


WIDE = {'i128', 'i256'}


def is_aggregate(ty):
    # struct / array values: the front end copies them whole (a struct
    # returned or passed by value, coerced to { i64, i64 } ...): the bytes go
    # through unchanged, which keeps the little-endian layout on both sides
    return ty.startswith('{') or ty.startswith('[') or ty.startswith('%') or ty.startswith('<{')


def rewrite_load(p):
    ind, dst, atom, vol, ty, ptr, extra = p
    if ty in ('i8', 'i1') or ty in WIDE or is_aggregate(ty):
        return None
    if atom:
        raise ValueError('atomic load of %s' % ty)
    rest = tail_text(extra)
    if ty in INT:
        raw = tmp('raw')
        return ['%s%s = load %s%s, ptr %s%s' % (ind, raw, vol, ty, ptr, rest),
                '%s%s = call %s @llvm.bswap.%s(%s %s)' % (ind, dst, ty, ty, ty, raw)], ty
    if ty in FLT or ty == 'ptr':
        ity = FLT.get(ty, 'i32')
        raw, sw = tmp('raw'), tmp('sw')
        return ['%s%s = load %s%s, ptr %s%s' % (ind, raw, vol, ity, ptr, rest),
                '%s%s = call %s @llvm.bswap.%s(%s %s)' % (ind, sw, ity, ity, ity, raw),
                '%s%s = %s %s %s to %s' % (ind, dst, 'inttoptr' if ty == 'ptr' else 'bitcast', ity, sw, ty)], ity
    raise ValueError('load of type %s' % ty)


def rewrite_store(p):
    ind, atom, vol, ty, val, ptr, extra = p
    if ty in ('i8', 'i1') or ty in WIDE or ty == '{aggregate}':
        return None
    if atom:
        raise ValueError('atomic store of %s' % ty)
    rest = tail_text(extra)
    if ty in INT:
        sw = tmp('sw')
        return ['%s%s = call %s @llvm.bswap.%s(%s %s)' % (ind, sw, ty, ty, ty, val),
                '%sstore %s%s %s, ptr %s%s' % (ind, vol, ty, sw, ptr, rest)], ty
    if ty in FLT or ty == 'ptr':
        ity = FLT.get(ty, 'i32')
        cv, sw = tmp('cv'), tmp('sw')
        conv = ('ptrtoint ptr %s to %s' % (val, ity)) if ty == 'ptr' else ('bitcast %s %s to %s' % (ty, val, ity))
        return ['%s%s = %s' % (ind, cv, conv),
                '%s%s = call %s @llvm.bswap.%s(%s %s)' % (ind, sw, ity, ity, ity, cv),
                '%sstore %s%s %s, ptr %s%s' % (ind, vol, ity, sw, ptr, rest)], ity
    raise ValueError('store of type %s' % ty)


VALNAME = re.compile(r'%[\w.\-]+')


def va_tainted(body):
    """values that point into the native argument area of a variadic
    function: the va_list objects given to llvm.va_start / va_copy, what is
    loaded from them, and anything derived (gep, phi, select, casts)"""
    taint = set()
    for l in body:
        m = re.search(r'@llvm\.va_(?:start|copy)[\w.]*\(ptr (?:nonnull )?(%[\w.\-]+)', l)
        if m:
            taint.add(m.group(1))
    changed = True
    while changed:
        changed = False
        for l in body:
            m = re.match(r'^\s*(%[\w.\-]+) = (.*)$', l)
            if not m or m.group(1) in taint:
                continue
            dst, rhs = m.groups()
            op = rhs.split(' ', 1)[0]
            names = set(VALNAME.findall(rhs))
            if op == 'load':
                p = parse_load(l)
                if p and p[5] in taint:
                    taint.add(dst); changed = True
            elif op in ('getelementptr', 'phi', 'select', 'bitcast', 'inttoptr', 'ptrtoint', 'add', 'and', 'or') \
                    and names & taint:
                taint.add(dst); changed = True
    return taint


# ----------------------------------------------------------------- main --
def main():
    args = sys.argv[1:]
    le_globals = None
    if args and args[0] == '--le-globals':           # the variables the little-endian world defines
        le_globals = set(open(args[1], encoding='utf-8').read().split())
        args = args[2:]
    src, dst = args[0], args[1]
    lines = open(src, encoding='utf-8').read().split('\n')
    for l in lines:
        m = re.match(r'^(%[\w.$\-"]+) = type (.*)$', l)
        if m:
            NAMED[m.group(1)] = m.group(2).strip()
    # variables defined in native code (picolibc's stderr ...): read and written as they are
    native = set()
    if le_globals is not None:
        for l in lines:
            m = re.match(r'^(@[\w.$\-"]+) = (.*)$', l)
            if m and re.search(r'\bexternal\b', m.group(2)) and m.group(1) not in le_globals:
                native.add(m.group(1))
    out, used, ptr_globals = [], set(), []
    in_fn = None
    fn_body = []
    has_ctors = any(l.startswith('@llvm.global_ctors') for l in lines)
    errors = []

    def is_native(ptr):
        if not native:
            return False
        if ptr in native:
            return True
        m = re.search(r'ptr (@[\w.$\-"]+)', ptr)       # getelementptr (..., ptr @g, ...)
        return bool(m and ptr.startswith('getelementptr') and m.group(1) in native)

    def flush_function(body):
        variadic = any('llvm.va_start' in l or 'llvm.va_copy' in l for l in body)
        taint = va_tainted(body) if variadic else set()
        res = []
        # wide integer loads (memcmp / memcpy lowered to i128): left as byte
        # blocks when only compared for equality or stored again
        for l in body:
            p = parse_load(l)
            if p and p[4] in WIDE:
                d = p[1]
                for u in body:
                    if re.search(re.escape(d) + r'(?![\w.\-])', u) and u.strip().split(' = ')[0] != d:
                        ok = re.search(r'icmp (eq|ne) i\d+ ', u) or \
                            (u.lstrip().startswith('store ') and parse_store(u)[4] == d)
                        if not ok:
                            raise ValueError('%s load used as a value: %s' % (p[4], u.strip()))
        for l in body:
            if UNSUPPORTED.search(l):
                raise ValueError('atomic read-modify-write: ' + l.strip())
            r = None
            p = parse_load(l)
            if p:
                if p[5] not in taint and not is_native(p[5]):
                    r = rewrite_load(p)
            else:
                p = parse_store(l)
                if p and p[5] not in taint and not is_native(p[5]):
                    r = rewrite_store(p)
            if r:
                res += r[0]
                used.add(r[1])
            else:
                res.append(l)
        return res

    for lineno, l in enumerate(lines, 1):
        try:
            if in_fn is not None:
                fn_body.append(l)
                if l == '}':
                    out += flush_function(fn_body)
                    in_fn, fn_body = None, []
                continue
            if l.startswith('define '):
                in_fn = re.search(r'@([\w.$\-"]+)\(', l).group(1)
                fn_body = [l]
                continue
            if l.startswith('@') and not l.startswith('@llvm.'):
                nl, pg = convert_global(l)
                out.append(nl)
                if pg:
                    ptr_globals.append(pg)
                continue
            out.append(l)
        except ValueError as e:
            errors.append('%s:%d: %s' % (src, lineno, e))
            if in_fn is not None:
                in_fn, fn_body = None, []
    if errors:
        print('\n'.join(errors[:20]), file=sys.stderr)
        sys.exit(1)
    if ptr_globals:
        if has_ctors:
            print('%s: module already has global constructors' % src, file=sys.stderr)
            sys.exit(1)
        body = ['define internal void @__leswap_ptrs() {', 'entry:']
        k = 0
        for name, offs in ptr_globals:
            for off in offs:
                k += 1
                body += ['  %%p%d = getelementptr i8, ptr %s, i32 %d' % (k, name, off),
                         '  %%v%d = load i32, ptr %%p%d, align 1' % (k, k),
                         '  %%s%d = call i32 @llvm.bswap.i32(i32 %%v%d)' % (k, k),
                         '  store i32 %%s%d, ptr %%p%d, align 1' % (k, k)]
        body += ['  ret void', '}']
        out += body
        out.append('@llvm.global_ctors = appending global [1 x { i32, ptr, ptr }] '
                   '[{ i32, ptr, ptr } { i32 101, ptr @__leswap_ptrs, ptr null }]')
        used.add('i32')
    decls = {l.split('(')[0] for l in out if l.startswith('declare ')}
    for ty in sorted(used):
        d = 'declare %s @llvm.bswap.%s(%s)' % (ty, ty, ty)
        if d.split('(')[0] not in decls:
            out.append(d)
    open(dst, 'w', encoding='utf-8', newline='\n').write('\n'.join(out))


if __name__ == '__main__':
    main()
