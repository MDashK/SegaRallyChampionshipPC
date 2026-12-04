"""make_patch.py - builds the patch data of the converter (RallyConv).

The port runs from a Sega Rally Championship PC folder made of the retail CD's
SRALLY folder plus two later additions:

  - the unofficial Direct3D patch (2012): RALLYD3D.EXE (the exact file the
    port was lifted from: md5 8cc247a15d40e10b4d300848308ce6cb, its winmm
    import renamed _INMM), the Direct3D resources (MODELS/, SCROLL/SKY/,
    SCROLL/ARCHIVE.BIN, SCROLL/320X240/, *.GST, PAL_*.BMP, LOCALIZE.DLL ...);
  - the "Sega Rally mod" (reworked engine sounds, loading screens and 2D
    backdrops, a better GAMEOVER.WAV).

Every retail CD (USA, Europe, Europe rerelease, Europe v2.11, v2.11 Xplosiv,
Japan) carries the same SRALLY data files, apart from RALLY.EXE and a few
others. This tool compares the working game folder with the CDs' SRALLY
folders and stores what the converter needs on top of the user's CD:

  - a file the same on every CD at another path: copied from there;
  - RALLYD3D.EXE and files close to a CD file: deltas against the user's
    disc (one per distinct source: the converter takes the one whose source
    md5 matches);
  - the rest (not on the CDs at all): stored whole.

Files the game makes or that the port does not use are left out (saves,
logs, settings, help, the linker map, the docs).

Usage (developer side):
  python tools/converter/make_patch.py --game _Game --out tools/converter/RallyConv/patch.bin
         --cd "<CD 1>/SRALLY" --cd "<CD 2>/SRALLY" ...

Patch format (little endian, zlib-compressed as a whole):
  "RLYP" u32 version=1, u32 count, then per entry:
    str target (relative, '/' separators), str source ('' = stored whole),
    16 bytes source md5 (zeros if none), 16 bytes target md5, u32 target size,
    u32 ops length, ops
  str = u16 length + UTF-8. ops: 0x00 varint offset, varint length = copy
  from the source; 0x01 varint length, bytes = add. Several entries may name
  the same target: the converter applies the first whose source matches.
"""
import argparse, hashlib, os, struct, sys, zlib

SKIP_DIRS = ('BGM', 'DOCS')
SKIP_FILES = {'RALLY_LOG.TXT', 'RALLY_PORT.INI', 'RALLY.INI', 'NATIVECHECK', 'NONATIVE', 'SHOTS',
              'SRALLY_0',            # the player's records (the game makes it)
              'RALLY.MAP', 'SRALLY.HLP', 'SRALLY.GID', 'SRALLY.ICO', 'RALLY.EXE', 'DUMPNOW'}


def varint(n):
    out = bytearray()
    while True:
        b = n & 0x7f
        n >>= 7
        if n: out.append(b | 0x80)
        else:
            out.append(b)
            return bytes(out)


def delta(old, new, k=8):
    """copy/add ops turning old into new (greedy, an index of k-byte blocks)"""
    index = {}
    for i in range(len(old) - k + 1):
        index.setdefault(old[i:i + k], []).append(i)
    ops = bytearray()
    lit = bytearray()
    def flush():
        if lit:
            ops.extend(b'\x01' + varint(len(lit)) + lit)
            lit.clear()
    i, prev = 0, -1
    n = len(new)
    while i < n:
        best_len, best_off = 0, 0
        cands = []
        if 0 <= prev < len(old): cands.append(prev)
        cands += index.get(new[i:i + k], [])[-16:]
        for o in cands:
            l = 0
            while i + l < n and o + l < len(old) and new[i + l] == old[o + l]: l += 1
            if l > best_len: best_len, best_off = l, o
        if best_len >= 12:
            flush()
            ops.extend(b'\x00' + varint(best_off) + varint(best_len))
            i += best_len
            prev = best_off + best_len
        else:
            lit.append(new[i])
            i += 1
            prev = -1
    flush()
    return bytes(ops)


def apply(old, ops, size):
    out = bytearray()
    p = 0
    def vi():
        nonlocal p
        v = s = 0
        while True:
            b = ops[p]; p += 1
            v |= (b & 0x7f) << s; s += 7
            if not b & 0x80: return v
    while p < len(ops):
        t = ops[p]; p += 1
        if t == 0:
            o = vi(); l = vi(); out += old[o:o + l]
        else:
            l = vi(); out += ops[p:p + l]; p += l
    assert len(out) == size
    return bytes(out)


def tree(root):
    out = {}
    for dp, dn, fn in os.walk(root):
        for f in fn:
            p = os.path.join(dp, f)
            out[os.path.relpath(p, root).replace(os.sep, '/')] = p
    return out


def md5(b): return hashlib.md5(b).digest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--game', required=True, help='the working game folder (_Game)')
    ap.add_argument('--cd', action='append', required=True, help="a CD's SRALLY folder (every variant)")
    ap.add_argument('--out', required=True)
    a = ap.parse_args()

    cds = []
    for root in a.cd:
        t = {k.upper(): (k, p) for k, p in tree(root).items()}
        cds.append({k: open(p, 'rb').read() for k, (_, p) in t.items()})
        print('CD', root, len(t), 'files')
    # path -> bytes, for files the same on every CD
    common = {k: b for k, b in cds[0].items() if all(c.get(k) == b for c in cds[1:])}
    by_md5 = {}
    for k, b in common.items(): by_md5.setdefault(md5(b), k)
    # per CD: md5 -> path (the same file under another name on some discs: the
    # Joliet SCROBJ/VSBESTLAP.BMP is the VSBEST~1.BMP the game asks for)
    cd_md5 = []
    for c in cds:
        m = {}
        for k, b in c.items(): m.setdefault(md5(b), k)
        cd_md5.append(m)

    entries = []
    stats = {'cd': 0, 'copy': 0, 'delta': 0, 'whole': 0}
    game = tree(a.game)
    for rel in sorted(game, key=str.upper):
        up = rel.upper()
        if up.split('/')[0] in SKIP_DIRS or os.path.basename(up) in SKIP_FILES or os.path.basename(up).startswith('SHOT_'):
            continue
        new = open(game[rel], 'rb').read()
        tm = md5(new)
        if common.get(up) == new:
            stats['cd'] += 1                     # the converter copies the CD's file
            continue
        if tm in by_md5:                         # the same file at another path on every CD
            src = by_md5[tm]
            entries.append((rel, src, md5(common[src]), tm, len(new), b'\x00' + varint(0) + varint(len(new))))
            stats['copy'] += 1
            continue
        paths = [m.get(tm) for m in cd_md5]
        if all(paths):                           # on every CD, not at the same path on all
            for src in sorted(set(paths)):
                entries.append((rel, src, tm, tm, len(new), b'\x00' + varint(0) + varint(len(new))))
            stats['copy'] += 1
            print('  copy   %-26s from %s' % (rel, ', '.join(sorted(set(paths)))))
            continue
        # a delta against the same-named file (or RALLY.EXE for the D3D exe), one per distinct source
        base = 'RALLY.EXE' if up == 'RALLYD3D.EXE' else up
        srcs = {}
        if all(base in c for c in cds):
            for c in cds: srcs.setdefault(md5(c[base]), c[base])
        whole = len(zlib.compress(new, 9))
        ds = []
        for sm, sb in srcs.items():
            ops = delta(sb, new)
            assert apply(sb, ops, len(new)) == new
            ds.append((sm, ops))
        # the exe always as deltas: the tool never carries the game's program
        if ds and (up == 'RALLYD3D.EXE' or sum(len(zlib.compress(o, 9)) for _, o in ds) < whole * 0.7):
            for sm, ops in ds:
                entries.append((rel, base, sm, tm, len(new), ops))
            stats['delta'] += 1
            print('  delta  %-26s %d source(s), %d bytes packed' % (rel, len(ds), sum(len(zlib.compress(o, 9)) for _, o in ds)))
        else:
            entries.append((rel, '', b'\0' * 16, tm, len(new), b'\x01' + varint(len(new)) + new))
            stats['whole'] += 1

    def s(x):
        b = x.encode('utf-8')
        return struct.pack('<H', len(b)) + b
    out = bytearray(b'RLYP' + struct.pack('<II', 1, len(entries)))
    for tgt, src, sm, tm, size, ops in entries:
        out += s(tgt) + s(src) + sm + tm + struct.pack('<II', size, len(ops)) + ops
    z = zlib.compress(bytes(out), 9)
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    open(a.out, 'wb').write(z)
    print('files from the CD: %(cd)d; copied from another path: %(copy)d; deltas: %(delta)d; whole: %(whole)d' % stats)
    print('wrote', a.out, len(z), 'bytes (', len(entries), 'entries )')


if __name__ == '__main__':
    main()
