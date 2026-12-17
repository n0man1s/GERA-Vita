"""<level>_P_AStar.bpd: the AI navigation mesh (reader).
Header +0x58 areas (16 bytes) / +0x5c count, +0x60 vertices (vec3) / +0x64 count, +0x68 zones (12 bytes:
{BSP nodes, u32, u8 zone id}) / +0x6c count. Area: +4 u8 vertex count, +5 u8 neighbour count, +8 -> u16 vertex
indices, +0xc -> neighbours {u16 area & 0x3fff, u8 edge vertex i, u8 edge vertex j} (indices into the area's list).
BSP node (0x18): plane a, b, c, d, front, back (as floats holding ints; <= 0 = leaf -1 - area)."""
import struct, sys
class Nav:
    def __init__(s, d):
        s.d = d
        ao, an, vo, vn, zo, zn = struct.unpack_from('<6I', d, 0x58)
        s.verts = [struct.unpack_from('<3f', d, vo + 12 * i) for i in range(vn)]
        s.areas = []
        for i in range(an):
            a = ao + 16 * i
            w0, nv, nn = struct.unpack_from('<IBB', d, a)[0], d[a + 4], d[a + 5]
            vp, np_ = struct.unpack_from('<2I', d, a + 8)
            vi = list(struct.unpack_from(f'<{nv + nn}H', d, vp)) if vp else []
            nb = [struct.unpack_from('<HBB', d, np_ + 4 * k) for k in range(nn)] if np_ else []
            s.areas.append(dict(w0=w0, raw=d[a:a + 8], nv=nv, nn=nn, vi=vi, nb=[(x & 0x3fff, x >> 14, e0, e1) for x, e0, e1 in nb]))
        s.zones = []
        for i in range(zn):
            p, w1 = struct.unpack_from('<2I', d, zo + 12 * i); z = d[zo + 12 * i + 8]
            s.zones.append(dict(bsp=p, w1=w1, id=z))
    def poly(s, i):
        a = s.areas[i]; return [s.verts[v] for v in a['vi'][:a['nv'] + a['nn']]]
    def bsp(s, zone, p):
        z = [x for x in s.zones if x['id'] == (zone & 0x7fffffff)]
        if not z: return -1
        b = z[0]['bsp']; k = 0
        while True:
            a, bb, c, dd, f, bk = struct.unpack_from('<4f2i', s.d, b + 0x18 * k)
            k = bk if a * p[0] + bb * p[1] + c * p[2] + dd < 0 else f
            if k <= 0: return -1 - k
    def inside(s, i, p):                                    # (inside, |z - mean z|)
        a = s.areas[i]; n = a['nv'] + a['nn']; side = None; zs = 0.0
        for k in range(n):
            v0 = s.verts[a['vi'][k]]; v1 = s.verts[a['vi'][(k + 1) % n]]
            zs += v0[2]
            ex, ey = v1[0] - v0[0], v1[1] - v0[1]; L = (ex * ex + ey * ey) ** 0.5
            c = ((p[1] - v0[1]) * ex - (p[0] - v0[0]) * ey) / L
            if abs(c) >= EPS:
                if side is None: side = c >= 0
                elif side != (c >= 0): return False, 0
        return True, abs(p[2] - zs / n)
EPS = 0.05
if __name__ == '__main__':
    sys.path.insert(0, 'tools'); import viv
    lv = sys.argv[1]
    b = open(lv + '/level.viv', 'rb').read(); f = {n: b[o:o + s] for n, o, s in viv.read_entries(b)}
    N = Nav(f[[n for n in f if n.endswith('_AStar.bpd')][0]])
    print(len(N.areas), 'areas', len(N.verts), 'vertices', [(z['id'], z['w1']) for z in N.zones])
    import collections
    print('nv', collections.Counter(a['nv'] for a in N.areas).most_common(6), 'nn', collections.Counter(a['nn'] for a in N.areas).most_common(6))
    print('first', N.areas[0])
