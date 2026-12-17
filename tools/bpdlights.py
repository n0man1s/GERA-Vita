"""The .bpd header's light records (+0x30 offset / +0x34 count, 0x7c bytes; registered)."""
import sys, os, struct, zlib; sys.path.insert(0, os.path.dirname(__file__)); import viv
ROOT = sys.argv[1]
for lv in sorted(os.listdir(os.path.join(ROOT, 'DATA/1'))):
    p = os.path.join(ROOT, 'DATA/1', lv, 'level.viv')
    if not os.path.exists(p): continue
    b = open(p, 'rb').read(); F = {n: b[o:o + s] for n, o, s in viv.read_entries(b)}
    nm = [n for n in F if n.endswith('_P.bpd')]
    if not nm: continue
    d = F[nm[0]]; off, n = struct.unpack_from('<II', d, 0x30)
    print(lv, 'records', n, 'at', hex(off))
    for i in range(min(n, int(sys.argv[2]) if len(sys.argv) > 2 else 3)):
        r = d[off + 0x7c * i: off + 0x7c * (i + 1)]
        print('  ', r.hex())
