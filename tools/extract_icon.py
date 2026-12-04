#!/usr/bin/env python3
"""Write the game's own icon (from the user's RALLYD3D.EXE) as an .ico and a
.rc that puts it in rally.exe. Run by the build; the icon is game material
and is never kept in the repository.

    python tools/extract_icon.py <RALLYD3D.EXE> <out.ico> <out.rc>
"""
import struct
import sys

import pefile

RT_ICON, RT_GROUP_ICON = 3, 14


def resources(pe, rtype):
    out = {}
    if not hasattr(pe, 'DIRECTORY_ENTRY_RESOURCE'):
        return out
    for t in pe.DIRECTORY_ENTRY_RESOURCE.entries:
        if t.id != rtype:
            continue
        for n in t.directory.entries:
            for lang in n.directory.entries:
                d = lang.data.struct
                out[n.id if n.id is not None else str(n.name)] = pe.get_data(d.OffsetToData, d.Size)
                break
    return out


def main():
    exe, ico, rc = sys.argv[1:4]
    pe = pefile.PE(exe)
    groups = resources(pe, RT_GROUP_ICON)
    icons = resources(pe, RT_ICON)
    if not groups:
        sys.exit('no icon in %s' % exe)
    grp = groups[sorted(groups, key=str)[0]]
    _, _, count = struct.unpack_from('<HHH', grp, 0)
    entries, images = [], []
    for i in range(count):
        w, h, colors, res, planes, bits, size, nid = struct.unpack_from('<BBBBHHIH', grp, 6 + 14 * i)
        data = icons.get(nid)
        if data is None:
            continue
        entries.append((w, h, colors, res, planes, bits, len(data)))
        images.append(data)
    offset = 6 + 16 * len(entries)
    blob = struct.pack('<HHH', 0, 1, len(entries))
    for (w, h, colors, res, planes, bits, size), data in zip(entries, images):
        blob += struct.pack('<BBBBHHII', w, h, colors, res, planes, bits, size, offset)
        offset += size
    blob += b''.join(images)
    open(ico, 'wb').write(blob)
    open(rc, 'w').write('1 ICON "%s"\n' % ico.replace('\\', '/'))
    print('icon: %d images -> %s' % (len(entries), ico))


if __name__ == '__main__':
    main()
