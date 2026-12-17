"""loco.dat (level.viv): the character move action's locomotion sets (loader; table looked up with the CRC of the AnimationSet's clip reference).
Layout: {u32 n, u32 table}; table: n x {u32 set, u32 CRC} sorted by CRC; set (0x14): {u32 count, u32 records,
u32, f32, f32}; records: count x u32 -> record (0x30): {u32 traj0 (0x1e0), u32 traj1 (0x1e0), f32 +8, +0xc,
+0x10, +0x14, +0x18, +0x1c, +0x20, u8 +0x24, +0x25, +0x26, +0x27, u32 +0x28 data, u32 +0x2c size}."""
import struct, sys, zlib
def load(d):
    n, off = struct.unpack_from('<2I', d, 0)
    sets = {}
    for i in range(n):
        p, crc = struct.unpack_from('<2I', d, off + 8 * i)
        cnt, arr, w2 = struct.unpack_from('<3I', d, p); f3, f4 = struct.unpack_from('<2f', d, p + 12)
        recs = []
        for k in range(cnt):
            r = struct.unpack_from('<I', d, arr + 4 * k)[0]
            t0, t1 = struct.unpack_from('<2I', d, r)
            fl = struct.unpack_from('<7f', d, r + 8)
            b = d[r + 0x24:r + 0x28]
            dp, ds = struct.unpack_from('<2I', d, r + 0x28)
            recs.append(dict(off=r, t0=t0, t1=t1, f=fl, b=tuple(b), data=dp, size=ds))
        sets[crc] = dict(off=p, w2=w2, f3=f3, f4=f4, recs=recs)
    return sets
if __name__ == '__main__':
    sys.path.insert(0, 'tools'); import viv, bpd as bm
    lv = sys.argv[1]
    b = open(lv + '/level.viv', 'rb').read(); f = {n: b[o:o + s] for n, o, s in viv.read_entries(b)}
    B = bm.Bpd(f[[n for n in f if n.endswith('_P.bpd')][0]])
    N = {zlib.crc32(s.encode('latin-1')): s for s in B.strs}
    S = load(f['loco.dat'])
    for crc, s in S.items():
        print(f"{crc:08x} {N.get(crc, '?'):60s} n={len(s['recs'])} w2={s['w2']:#x} f3={s['f3']:.3f} f4={s['f4']:.3f}")
        for r in s['recs']:
            print('     ', ' '.join(f'{x:7.3f}' for x in r['f']), r['b'], hex(r['size']))
