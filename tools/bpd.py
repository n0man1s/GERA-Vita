"""1_10_P.bpd (PROPERTYDATA): string table, class schemas, object instances. Layout per the engine's
reader."""
import struct, collections
class Bpd:
    def __init__(self, d):
        self.d = d
        h = struct.unpack_from('<24I', d, 0)
        self.h = h
        st = h[21]; n = struct.unpack_from('<I', d, st)[0]
        offs = struct.unpack_from(f'<{n}I', d, st + 4)
        self.strs = [d[st + o:d.index(b'\0', st + o)].decode('latin-1') for o in offs]
        # classes at +0x40 (count +0x44): records {name, size, ...}
        self.classes = []
        p = h[16]
        for i in range(h[17]):
            name, size = struct.unpack_from('<2I', d, p)
            self.classes.append((self.strs[name], p, size)); p += size
        # instances at +0x48 (count +0x4c): {name, class, size, rot 3x3, pos 3, fields...}
        self.objs = []
        p = h[18]
        for i in range(h[19]):
            name, cls, size = struct.unpack_from('<3I', d, p)
            m = struct.unpack_from('<12f', d, p + 12)
            self.objs.append(dict(name=self.strs[name], cls=self.strs[cls], off=p, size=size, rot=m[:9], pos=m[9:12]))
            p += size

def schema(B, clsname):
    """fields of a class including parents: [(name crc, type, offset)]"""
    out = []
    by = {n: (p, s) for n, p, s in B.classes}
    while clsname in by:
        p, s = by[clsname]
        name, size, parent, nf = struct.unpack_from('<4I', B.d, p)
        for k in range(nf):
            out.append(struct.unpack_from('<3I', B.d, p + 16 + 12 * k))
        clsname = B.strs[parent] if 0 < parent < len(B.strs) else None
    return out

def fields(B, obj, N):
    """{field name: value} of an instance; values at record + 0x3c + offset."""
    res = {}
    for h, t, off in schema(B, obj['cls']):
        a = obj['off'] + 0x3c + off
        w, = struct.unpack_from('<I', B.d, a); f, = struct.unpack_from('<f', B.d, a)
        res[N.get(h, hex(h))] = (t, round(f, 4) if t == 2 else w)
    return res
