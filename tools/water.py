"""Reference for CRefraction's water surface (grid and constants, noise frame), written independently of port/src/render/eagl_water.c. tools/watertest.c prints the same lines
from the C code; compare with diff. Usage: python3 tools/water.py"""
import math, struct
f32 = lambda x: struct.unpack('<f', struct.pack('<f', x))[0]

def quant_sincos(a):
    n = int(f32(a * f32(2670176.75)))            # the float product truncated
    x = n * f32(3.74507039e-07)                  # x87
    return f32(math.sin(x)), f32(math.cos(x))

def mm(A, B):
    return [f32(sum(A[r * 4 + k] * B[k * 4 + c] for k in range(4))) for r in range(4) for c in range(4)]

def eye4(): return [1.0 if r == c else 0.0 for r in range(4) for c in range(4)]

def grid(fov, aspect):
    t = math.tan(fov * 0.5) * aspect
    A = f32(t * t); B = f32(math.sqrt(A + 1.0)); K = f32(A / f32(f32(B * B) - A))
    rows = []; a = f32(-0.464226276); T = 0.0
    while True:
        te = math.tan(a); T = f32(te)
        W = f32(math.sqrt((te * T + 1.0) * K)); rows.append((T, W))
        a += f32(0.0386855230)
        if not (1.5675725332137684 > a): break
    if f32(258.559998) > T:
        rows.append((f32(258.559998), f32(math.sqrt((f32(258.559998) ** 2 + 1.0) * K))))
    verts = []
    for T, W in rows:
        for c in range(29): verts.append((f32(f32(f32(c * f32(1 / 14.0)) - 1.0) * W), 0.0, T, 1.0))
    quads = [(r * 29 + c, r * 29 + c + 29, r * 29 + c + 30, r * 29 + c + 1) for r in range(len(rows) - 1) for c in range(28)]
    return verts, quads

def setup(pos, fwd, tan_x, tan_y, vp, scr, z):
    fov = f32(math.atan(tan_y) * 2.0); aspect = f32(1.0 / f32(tan_y / tan_x))
    vpa = [f32(vp[0] * 2 / scr[0]), f32(vp[1] * 2 / scr[1]), f32((vp[2] + 1) / scr[0]), f32((vp[3] + 1) / scr[1])]
    x, y, zz = pos; fx, fy, fz = fwd
    h = f32(zz - z)
    eye = [x, h, -y, 0.5]
    hs = f32(1e-10) if 1e-10 > h else h
    S = [hs if (r == c and r < 3) else (1.0 if r == c == 3 else 0.0) for r in range(4) for c in range(4)]
    def Ry(a):
        s, c = quant_sincos(a); M = eye4(); M[0] = c; M[2] = -s; M[8] = s; M[10] = c; return M
    def Rz(a):
        s, c = quant_sincos(a); M = eye4(); M[0] = c; M[1] = s; M[4] = -s; M[5] = c; return M
    T = eye4(); T[12] = x; T[14] = -y
    world = mm(mm(S, Ry(f32(math.atan2(fx, -fy)))), T)
    tex = mm(S, Ry(f32(math.atan2(fx, fy)))); tex[12] = f32(tex[12] + x); tex[14] = f32(tex[14] + y)
    hf = f32(fov * 0.5); c, s = f32(math.cos(hf)), f32(math.sin(hf)); cot = f32(c / s)
    q = f32(f32(1034.24) / f32(f32(1034.24) - 0.25))
    P = [0.0] * 16; P[0] = f32(cot / aspect); P[5] = cot; P[10] = q; P[11] = 1.0; P[14] = f32(-q * 0.25)
    e = [x, h, -y]; at = [f32(fx + x), f32(f32(h + fz) - f32(0.15)), f32(-fy - y)]
    zax = [at[i] - e[i] for i in range(3)]; l = math.sqrt(sum(v * v for v in zax)); zax = [v / l for v in zax]
    up = [0.0, 1.0, 0.0]
    xax = [up[1] * zax[2] - up[2] * zax[1], up[2] * zax[0] - up[0] * zax[2], up[0] * zax[1] - up[1] * zax[0]]
    l = math.sqrt(sum(v * v for v in xax)); xax = [v / l for v in xax]
    yax = [zax[1] * xax[2] - zax[2] * xax[1], zax[2] * xax[0] - zax[0] * xax[2], zax[0] * xax[1] - zax[1] * xax[0]]
    V = [xax[0], yax[0], zax[0], 0, xax[1], yax[1], zax[1], 0, xax[2], yax[2], zax[2], 0,
         -sum(xax[i] * e[i] for i in range(3)), -sum(yax[i] * e[i] for i in range(3)), -sum(zax[i] * e[i] for i in range(3)), 1]
    mat = mm(V, P)
    M = mm([f32(0.03) if (r == c and r < 3) else (1.0 if r == c == 3 else 0.0) for r in range(4) for c in range(4)],
           Rz(f32(math.atan2(-fy, fx) - f32(1.57079637))))
    bump = [-M[0], -M[1], -M[4], -M[5]]
    return fov, aspect, vpa, eye, world, mat, tex, bump

def noise_frames(steps):
    t, out = 0.0, []
    for vb in steps:
        t = f32(f32(vb * 0.5) + t)
        if t >= 30.0: t = f32(t - f32(f32(f32(int(t)) * f32(1 / 30.0)) * 30.0))
        out.append((t, int(f32(t / f32(30 / 17.0)))))
    return out

CAMS = [((10.0, -4.0, 1.7), (0.6, 0.8, 0.0), -12.52),
        ((-3.5, 20.25, 2.4), (-0.3, -0.9, -0.3162278), 0.0),
        ((594.0, 625.0, 0.3), (0.0, 0.98, 0.199), -1.43),
        ((1.0, 1.0, -0.5), (1.0, 0.0, 0.0), 0.0)]

if __name__ == '__main__':
    tan_y = f32(0.434812); tan_x = f32(0.767327)       # (fixed values, as watertest.c)
    vp = (0.0, 0.0, 960.0, 544.0); scr = (960.0, 544.0)
    g = None
    for i, (p, fw, z) in enumerate(CAMS):
        fov, aspect, vpa, eye, world, mat, tex, bump = setup(p, fw, tan_x, tan_y, vp, scr, z)
        if g is None:
            g = grid(fov, aspect)
            v, q = g
            print('grid %d verts %d quads' % (len(v), len(q)))
            for k in (0, 1, 28, 29, 500, 1536, 1565): print('v%d %.6g %.6g %.6g' % (k, v[k][0], v[k][2], v[k][3]))
            print('q0 %d %d %d %d  qlast %d %d %d %d' % (q[0] + q[-1]))
        print('cam%d vp %s' % (i, ' '.join('%.6g' % x for x in vpa)))
        print('cam%d eye %s' % (i, ' '.join('%.6g' % x for x in eye)))
        for nm, M in (('world', world), ('mat', mat), ('tex', tex)):
            print('cam%d %s %s' % (i, nm, ' '.join('%.5g' % (x if abs(x) > 1e-6 else 0.0) for x in M)))
        print('cam%d bump %s' % (i, ' '.join('%.6g' % x for x in bump)))
    steps = [1.0] * 70 + [2.0, 3.5, 1.0] * 20
    for k, (t, fr) in enumerate(noise_frames(steps)):
        if k % 7 == 0: print('noise %d t %.6g frame %d' % (k, t, fr))
