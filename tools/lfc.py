"""levelfile.lfc reader: objects {class CRC, attributes}; names resolved by hashing strings dumped from your own
default.xbe (`strings -n 2 default.xbe | sort -u > xbe_strings.txt`, never committed)."""
STRINGS = "xbe_strings.txt"
import struct, zlib, collections
_names = None
def names():
    global _names
    if _names is None:
        _names = {}
        for s in open(STRINGS, encoding='latin-1').read().split('\n'):
            s = s.strip()
            for t in {s, s.split('::')[-1]}:
                if t: _names.setdefault(zlib.crc32(t.encode('latin-1')), t)
    return _names
def load(d):
    n, tab = struct.unpack_from('<2I', d, 8)
    objs = []
    for i in range(n):
        ch, na, off = struct.unpack_from('<3I', d, tab + 12 * i)
        recs = []
        for k in range(na):
            ro, = struct.unpack_from('<I', d, off + 4 * k)
            ah, t, cnt, v = struct.unpack_from('<4I', d, ro)
            recs.append((ah, t, cnt, v, ro))
        objs.append((ch, recs))
    return objs
def val(d, rec):
    ah, t, cnt, v, ro = rec
    f = lambda x: struct.unpack('<f', struct.pack('<I', x))[0]
    if cnt == 1: return f(v) if t == 2 else v
    return ('array', t, cnt, v)
