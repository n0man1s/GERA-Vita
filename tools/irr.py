#!/usr/bin/env python3
"""Irradiance volumes: the .bpd's volume table
(header +0x38 offset, +0x3c count) and the sampler for one position.

  irr.py <level dir> [x y z]     list the volumes and IrradianceVolumeTriggers; with a position: the triggers
                                 containing it and each volume's sample there
"""
import sys, os, struct
sys.path.insert(0, os.path.dirname(__file__))
import viv, bpd, lfc

BIG = 3.4028234663852886e+38
def node(d, base, i): return base + 0xa0 * i
def coeffs(d, n): return struct.unpack_from('<27f', d, n)

def nearest(d, best, n, ax, depth, p):      # kd-tree over the nodes' xy (+0x6c / +0x70)
    if not n or depth > 9: return
    f = p[ax] - struct.unpack_from('<f', d, n + 0x6c + 4 * ax)[0]
    l, r = struct.unpack_from('<2I', d, n + 0x90)
    near, far = (r, l) if f >= 0 else (l, r)
    nearest(d, best, near, ax ^ 1, depth + 1, p)
    if f * f < best[1]: nearest(d, best, far, ax ^ 1, depth + 1, p)
    x, y = struct.unpack_from('<2f', d, n + 0x6c)
    q = (y - p[1]) ** 2 + (x - p[0]) ** 2
    if q < best[1]: best[0], best[1] = n, q

def closest_tri(p5, p6, p7, p8):            # (xy), ported with the executable's branch structure
    """(inside, distance^2 of the closest point, w0, w1, w2)"""
    f13 = p6[0] - p5[0]; f10 = p6[1] - p5[1]; f6 = p7[0] - p5[0]; f16 = p7[1] - p5[1]
    f4 = f10 * f10 + f13 * f13; f3 = f16 * f10 + f6 * f13
    f7 = (p5[1] - p8[1]) * f10 + (p5[0] - p8[0]) * f13
    f11 = f16 * f16 + f6 * f6
    f8 = (p5[1] - p8[1]) * f16 + (p5[0] - p8[0]) * f6
    f14 = f8 * f3 - f11 * f7; f5 = abs(f11 * f4 - f3 * f3); f12 = f7 * f3 - f8 * f4
    f15, f9 = 0.0, 1.0
    L = None                                 # the label jumped to (the C port in port/src/render/eagl_irr.c uses goto)
    if f5 < f12 + f14:
        if 0.0 <= f14:
            if 0.0 <= f12:
                f7 = ((f8 + f11) - f3) - f7
                if f7 <= 0.0: f15 = 0.0
                else:
                    f11 = (f4 - f3 * 2.0) + f11; f15 = 1.0
                    if f7 < f11: f15 = f7 / f11; f9 = 1.0 - f15
                    else: f9 = 0.0
            else:
                f5 = f7 + f4
                if f5 <= f8 + f3:
                    if f5 <= 0.0: f15, f9 = 1.0, 0.0
                    else:
                        if f7 < 0.0: f15 = 0.0 - f7 / f4
                        f9 = 0.0
                else:
                    f5 = f5 - (f8 + f3); f11 = (f4 - f3 * 2.0) + f11
                    if f5 < f11: f9 = f5 / f11; f15 = 1.0 - f9
                    else: f15 = 0.0
        else:
            f5 = f8 + f11
            if f5 <= f7 + f3:
                f15 = 0.0
                if f5 > 0.0:
                    if 0.0 <= f8: f9 = 0.0
                    else: f9 = 0.0 - f8 / f11
            else:
                f5 = f5 - (f7 + f3); f11 = (f4 - f3 * 2.0) + f11; f15 = 1.0
                if f11 <= f5: f9 = 0.0
                else: f15 = f5 / f11; f9 = 1.0 - f15
    elif 0.0 <= f14:
        if 0.0 <= f12:
            f5 = 1.0 / f5
            return True, 0.0, (1.0 - f5 * f14) - f5 * f12, f5 * f14, f5 * f12
        if 0.0 <= f7: f9 = 0.0
        elif 0.0 - f7 < f4: f15 = (0.0 - f7) / f4; f9 = 0.0
        else: f15, f9 = 1.0, 0.0
    else:
        f15 = 0.0
        if 0.0 <= f12:
            if 0.0 <= f8: f9 = 0.0
            elif f11 <= 0.0 - f8: f15 = 0.0
            else: f9 = (0.0 - f8) / f11
        elif 0.0 <= f7:
            if 0.0 <= f8: f9 = 0.0
            elif 0.0 - f8 < f11: f9 = (0.0 - f8) / f11
        else:
            f9 = 0.0; f15 = 1.0
            if 0.0 - f7 < f4: f15 = (0.0 - f7) / f4; f9 = 0.0
    dx = (f15 * f13 + p5[0] + f9 * f6) - p8[0]; dy = (f15 * f10 + p5[1] + f9 * f16) - p8[1]
    return False, dy * dy + dx * dx, (1.0 - f15) - f9, f15, f9

def sample_vol(d, rec, p):
    off, cnt, root, prio, tt = rec
    if cnt == 1: return list(coeffs(d, off))
    if cnt < 3: raise NotImplementedError('type 2 (unused in all 53 levels)')
    best = [0, BIG]; nearest(d, best, node(d, off, root), 0, 0, p)
    n = best[0]; tris, ntri = struct.unpack_from('<2I', d, n + 0x84)
    bq = BIG; pick = None
    for k in range(ntri):
        i0, i1, i2 = d[tris + 3 * k:tris + 3 * k + 3]
        na, nb, nc = node(d, off, i0), node(d, off, i1), node(d, off, i2)
        pa, pb, pc = (struct.unpack_from('<2f', d, x + 0x6c) for x in (na, nb, nc))
        ins, q, w0, w1, w2 = closest_tri(pa, pb, pc, p)
        if ins: pick = (na, nb, nc, w0, w1, w2); break
        if q < bq: bq = q; pick = (na, nb, nc, w0, w1, w2)
    na, nb, nc, w0, w1, w2 = pick
    A, B, C = coeffs(d, na), coeffs(d, nb), coeffs(d, nc)
    return [A[i] * w0 + B[i] * w1 + C[i] * w2 for i in range(27)]

def main():
    lv = sys.argv[1]; b = open(os.path.join(lv, 'level.viv'), 'rb').read()
    F = {n: b[o:o + s] for n, o, s in viv.read_entries(b)}
    name = [n for n in F if n.endswith('_P.bpd')][0]; d = F[name]
    h = struct.unpack_from('<24I', d, 0)
    recs = [struct.unpack_from('<IHHIf', d, h[14] + 16 * i) for i in range(h[15] & 0xffff)]
    B = bpd.Bpd(d); N = lfc.names()
    p = [float(x) for x in sys.argv[2:5]] if len(sys.argv) > 4 else None
    for o in B.objs:
        if o['cls'] != 'IrradianceVolumeTrigger': continue
        f = bpd.fields(B, o, N); vid = f['VolumeID'][1]
        print(o['name'], 'volume', vid, 'type', f['VolumeType'][1], [round(x, 2) for x in o['pos']])
    for i, r in enumerate(recs):
        line = f'volume {i}: nodes {r[1]} root {r[2]} priority {r[3]} transition {r[4]}'
        if p: c = sample_vol(d, r, p); line += '  L0 %.3f %.3f %.3f  a %.3f %.3f %.3f  b %.3f %.3f %.3f' % tuple(c[:9])
        print(line)

if __name__ == '__main__': main()
