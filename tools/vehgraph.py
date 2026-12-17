"""The vehicle node graphs of <level>_P_AStar.bpd (header +0x70 / +0x74: per node group {group CRC, count, entries
{node name CRC, id bit, neighbour mask}}; +0x78 / +0x7c: 0x18-byte group connections), read.
Usage: vehgraph.py [level] [-v]"""
import sys, os, struct, zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import viv, bpd
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "GoldenEye Rogue Agent", "DATA", "1")
args = [a for a in sys.argv[1:] if not a.startswith('-')]; V = '-v' in sys.argv
for lv in sorted(os.listdir(ROOT)):
    if args and lv != args[0]: continue
    p = os.path.join(ROOT, lv, "level.viv")
    if not os.path.exists(p): continue
    b = open(p, "rb").read(); F = {n: b[o:o + s] for n, o, s in viv.read_entries(b)}
    an = [n for n in F if n.endswith("_AStar.bpd")]
    if not an: continue
    d = F[an[0]]; h = struct.unpack_from('<32I', d, 0)
    if h[29] == 0 and h[31] == 0: continue
    try: B = bpd.Bpd(F[[n for n in F if n.endswith("_P.bpd")][0]])
    except Exception: B = None
    names = {}
    if B:
        for s in B.strs: names[zlib.crc32(s.encode('latin-1'))] = s
        for o in B.objs: names[zlib.crc32(o['name'].encode('latin-1'))] = o['name']
    nm = lambda x: names.get(x, hex(x))
    tot = 0; partial = 0
    for i in range(h[29]):
        a, c, q = struct.unpack_from('<3I', d, h[28] + 12 * i)
        full = (1 << c) - 1; tot += c
        ents = [struct.unpack_from('<3I', d, q + 12 * k) for k in range(c)]
        nfull = sum(1 for x, y, z in ents if z | y == full)
        if nfull != c: partial += 1
        if V or nfull != c:
            print(lv, 'group', nm(a), c, 'nodes', '' if nfull == c else '(not complete: %d full)' % nfull)
            if V:
                for x, y, z in ents: print('     ', nm(x), y, bin(z))
    print(lv, '%d groups, %d nodes, %d incomplete groups, %d connections' % (h[29], tot, partial, h[31]))
    for i in range(h[31]):
        w = struct.unpack_from('<6I', d, h[30] + 24 * i)
        print('   conn', [nm(x) for x in w])
