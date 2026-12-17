#!/usr/bin/env python3
"""Reference for GERA's sprite particle system (port/src/particle/eagl_part.c), as the Xbox executable runs it. Original GERA code: the behaviour is re-implemented from notes, nothing is copied.

  particle.py <level dir> [def name ...]    every PARTICLE definition of the level (or the named ones) created at a
                                            fixed matrix and stepped 2 v-blanks a frame for 120 frames, with the
                                            quads each frame drawn, in the format of tools/parttest.c

Pieces:
  definition loader (PARTICLE objects of levelfile.lfc), pool (128 sprite systems, Priority),
  update, clock (v-blanks, wraps at 2^21),
  bounds, render update, visibility, draw (quads; helpers colour,
  vectors, spin), buckets (max-heaps by dist^2 + DepthBias, as uint32).
Float rules: SSE float32 where the executable uses SSE, x87 (53-bit) where it uses x87 (doubles here, rounded to
float32 at each store)."""
import sys, os, struct, zlib, math, warnings
import numpy as np
warnings.filterwarnings("ignore")

F = np.float32
def f32(x): return float(F(x))
def bits(x): return struct.unpack("<I", struct.pack("<f", x))[0]
crc = lambda s: zlib.crc32(s.encode("latin-1"))
U32 = 0xFFFFFFFF
VB = f32(59.939998626708984)            # v-blanks per second (lifetimes)
SIXTY_INV = f32(0.01666666753590107)    # (ages: 1/60)
R31 = 4.656612873077393e-10             # 2^-31

INT_FIELDS = {"Priority", "RandomSeed", "RenderType", "AlphaStart", "AlphaStartMax", "AlphaEnd", "ColorEndR", "ColorEndG",
              "ColorEndB", "ColorEndMaxR", "ColorEndMaxG", "ColorEndMaxB", "ColorStartR", "ColorStartG", "ColorStartB",
              "ColorStartMaxR", "ColorStartMaxG", "ColorStartMaxB", "EmitDelay", "EmitRate", "IndexUVType", "HorizCount",
              "VertCount"}
BOOL_FIELDS = {"DisableFog", "OrientEmitter", "MustStartVisible"}
FLOAT_FIELDS = ["PartLifetime", "SysLifetime", "LocMaxX", "LocMaxY", "LocMaxZ", "LocMinX", "LocMinY", "LocMinZ", "PartAccelX",
                "PartAccelY", "PartAccelZ", "VelMaxX", "VelMaxY", "VelMaxZ", "VelMinX", "VelMinY", "VelMinZ", "SizeEndScale",
                "SizeMaxHeight", "SizeMaxWidth", "SizeMinWidth", "SizeMinHeight", "SpinMinRPS", "SpinMaxRPS", "FadeInStop",
                "FadeOutStart", "DepthBias", "SizeEndScaleY", "PivotOffsetX", "PivotOffsetY", "RotOffsetMin", "RotOffsetMax",
                "UVAnimRate", "AxisX", "AxisY", "AxisZ", "WorldForceX", "WorldForceY", "WorldForceZ", "Irradiance", "NormalX",
                "NormalY", "NormalZ", "CullDistance", "ClipFadeDistance"]

def lfc_particles(lfc):
    """{ObjectType: (name or None, {field: raw u32 or string})} of the levelfile.lfc PARTICLE objects"""
    n, tab = struct.unpack_from("<2I", lfc, 8)
    names = {crc(x): x for x in list(INT_FIELDS) + list(BOOL_FIELDS) + FLOAT_FIELDS + ["ObjectType", "TextureName"]}
    out = {}
    for i in range(n):
        ch, na, off = struct.unpack_from("<3I", lfc, tab + 12 * i)
        if ch != crc("PARTICLE"): continue
        a = {}
        for k in range(na):
            ro, = struct.unpack_from("<I", lfc, off + 4 * k)
            ah, t, cnt, v = struct.unpack_from("<4I", lfc, ro)
            nm = names.get(ah)
            if not nm: continue
            if nm == "TextureName" and 0 < v < len(lfc): a[nm] = lfc[v:lfc.index(b"\0", v)].decode("latin-1")
            else: a[nm] = v
        out.setdefault(a.get("ObjectType", 0), a)      # the first of a CRC wins
    return out

def lfc_types(lfc, cls):
    """the ObjectTypes of a class's levelfile.lfc objects"""
    n, tab = struct.unpack_from("<2I", lfc, 8); out = set()
    for i in range(n):
        ch, na, off = struct.unpack_from("<3I", lfc, tab + 12 * i)
        if ch != crc(cls): continue
        for k in range(na):
            ro, = struct.unpack_from("<I", lfc, off + 4 * k)
            ah, t, cnt, v = struct.unpack_from("<4I", lfc, ro)
            if ah == crc("ObjectType"): out.add(v)
    return out

class Def:
    """one PARTICLE definition as the loader leaves it (missing fields read 0)"""
    def __init__(self, a):
        g = lambda k: a.get(k, 0)
        fl = lambda k: f32(struct.unpack("<f", struct.pack("<I", g(k) & U32))[0])
        si = lambda k: struct.unpack("<i", struct.pack("<I", g(k) & U32))[0]
        self.type = g("ObjectType"); self.texture = a.get("TextureName", "")
        for k in INT_FIELDS: setattr(self, k, si(k))
        for k in BOOL_FIELDS: setattr(self, k, (g(k) & U32) != 0)
        for k in FLOAT_FIELDS: setattr(self, k, fl(k))
        self.SizeMaxHeight = f32(F(self.SizeMaxHeight) * F(0.699999988079071))
        self.SizeMaxWidth = f32(F(self.SizeMaxWidth) * F(0.6363636255264282))
        self.SizeMinHeight = f32(F(self.SizeMinHeight) * F(0.699999988079071))
        self.SizeMinWidth = f32(F(self.SizeMinWidth) * F(0.6363636255264282))
        if self.SizeEndScaleY == 0.0: self.SizeEndScaleY = self.SizeEndScale
        self.EmitDelay = max(self.EmitDelay, 1); self.EmitRate = max(self.EmitRate, 1)
        for ax in "XYZ":                                  # max = max(max, min)
            for p in ("Loc", "Vel"):
                mn, mx = getattr(self, p + "Min" + ax), getattr(self, p + "Max" + ax)
                if mx < mn: setattr(self, p + "Max" + ax, mn)
    def v3(self, p): return [getattr(self, p + c) for c in "XYZ"]

# ---------------------------------------------------------------- small float32 helpers (SSE)
def add(a, b): return [f32(F(x) + F(y)) for x, y in zip(a, b)]
def sub(a, b): return [f32(F(x) - F(y)) for x, y in zip(a, b)]
def mul(a, s): return [f32(F(x) * F(s)) for x in a]
def cross(a, b):   # as the executable writes it (each term rounded)
    return [f32(F(a[1]) * F(b[2]) - F(a[2]) * F(b[1])), f32(F(a[2]) * F(b[0]) - F(a[0]) * F(b[2])), f32(F(a[0]) * F(b[1]) - F(a[1]) * F(b[0]))]
def norm_x87(v):   # length on the x87, then 1/len and the products in SSE (the executable's normalisations)
    L = f32(math.sqrt(float(F(v[0])) * float(F(v[0])) + float(F(v[2])) * float(F(v[2])) + float(F(v[1])) * float(F(v[1]))))
    if L == 0.0: return list(v)
    r = f32(F(1.0) / F(L)); return [f32(F(r) * F(x)) for x in v]
def rowmul(v, M):  # row vector (3) x 3x3 rows of M (4x4 row-major list of 16), SSE order a*m0 + b*m4 + c*m8
    return [f32(F(v[2]) * F(M[8 + c]) + F(v[1]) * F(M[4 + c]) + F(v[0]) * F(M[c])) for c in range(3)]
def xform(p, M): return [f32(F(p[2]) * F(M[8 + c]) + F(p[1]) * F(M[4 + c]) + F(p[0]) * F(M[c]) + F(M[12 + c])) for c in range(3)]
def mdot_rows(M, v):  # (row0 . v, row1 . v, row2 . v) with the executable's term order m2*v2 + m1*v1 + m0*v0
    return [f32(F(M[4 * r + 2]) * F(v[2]) + F(M[4 * r + 1]) * F(v[1]) + F(v[0]) * F(M[4 * r])) for r in range(3)]
def inverse_rows(M):  # the inverse of a rigid 4x4 (rows = axes, row 3 = position); 3x3 part = transpose
    return [M[0], M[4], M[8], 0, M[1], M[5], M[9], 0, M[2], M[6], M[10], 0, 0, 0, 0, 1]
IDENT = [1.0, 0, 0, 0, 0, 1.0, 0, 0, 0, 0, 1.0, 0, 0, 0, 0, 1.0]

SIN_TAB = [(f32(math.sin(i * 0.703125 * float(F(0.01745329238474369)))), f32(math.cos(i * 0.703125 * float(F(0.01745329238474369)))))
           for i in range(512)]   # (x87), indexed by round(81.32817 * angle) & 511
K_SIN = f32(81.32817077636719)

def rot_axis(axis, ang):
    if ang == 0.0: return IDENT
    i = int(np.rint(np.float64(F(K_SIN)) * np.float64(F(ang)))) & 0x1ff
    s, c = SIN_TAB[i]; x, y, z = (F(a) for a in axis); s, c = F(s), F(c); t = F(1.0) - c
    m0 = f32(x * x * t + c); m1 = f32(z * s + x * t * y); m2 = f32(x * z * t - s * y)
    m4 = f32(x * t * y - z * s); m5 = f32(y * y * t + c); m6 = f32(x * s + z * t * y)
    m8 = f32(s * y + x * z * t); m9 = f32(z * t * y - x * s); m10 = f32(z * z * t + c)
    return [m0, m1, m2, 0, m4, m5, m6, 0, m8, m9, m10, 0, 0, 0, 0, 1.0]

# render buckets: RenderType 0..2 -> 0x0d, 3 -> 0x10, 4..6 -> 0x1a, 7 -> 0x16, 8 -> 0x17; first-person
# muzzle effects 0x20
def bucket_of(rt):
    return {3: 0x10, 7: 0x16, 8: 0x17}.get(rt, 0x0d if 0 <= rt < 3 else 0x1a if 3 < rt < 7 else -1)

class System:
    def __init__(self, mgr, d):
        self.m, self.d = mgr, d
        clock = mgr.clock
        self.t_start = self.a0 = self.a1 = self.a2 = clock   # +0x278 / +0x280 / +0x284 / +0x288
        self.t_stop = 0.0                                    # +0x27c
        self.alive, self.emitting, self.auto = True, True, True   # +0x2a6 bits 0x01 / 0x02 / 0x20
        self.ev = [0.0] * 3; self.ea = [0.0] * 3              # emitter velocity / acceleration (+0x200 / +0x210): 0
        self.seed = mgr.rand() & 0x7fffffff
        self.local = list(IDENT); self.world = list(IDENT); self.parent = None
        self.updated = self.rupdated = False                  # +0x290 / +0x291
        self.must_visible = d.MustStartVisible; self.vis_count = 0   # +0x292 / +0x294
        self.irr = [1.0, 1.0, 1.0]                            # +0x268..+0x270
        self.bbox_done = False
        self.bucket = bucket_of(d.RenderType); self.fp_only = False
        self.spin = d.SpinMinRPS != 0.0                        # (it tests SpinMinRPS twice)
        self.fades = d.FadeInStop != 0.0 and d.FadeOutStart != 0.0
        self.infinite = d.SysLifetime == 0.0
        self.indexed = 1 <= d.IndexUVType <= 3
        self.has_axis = d.AxisX != 0.0 or d.AxisY != 0.0 or d.AxisZ != 0.0
        self.has_force = d.WorldForceX != 0.0 or d.WorldForceY != 0.0 or d.WorldForceZ != 0.0
        self.has_normal = self.has_axis and (d.NormalX != 0.0 or d.NormalY != 0.0 or d.NormalZ != 0.0)
        self.reset_dynamics()
        if self.fades:
            self.fa = f32(F(1.0) / F(d.FadeInStop)); self.fb = f32(F(1.0) / (F(d.FadeOutStart) - F(1.0)))
            self.fc = f32(F(1.0) - F(self.fb) * F(d.FadeOutStart))
        else: self.fa, self.fb, self.fc = 1.0, 1.0, 0.0
        self.c_start = [d.ColorStartR & 0xff, d.ColorStartG & 0xff, d.ColorStartB & 0xff]
        self.c_startmax = [d.ColorStartMaxR & 0xff, d.ColorStartMaxG & 0xff, d.ColorStartMaxB & 0xff]
        self.c_end = [d.ColorEndR & 0xff, d.ColorEndG & 0xff, d.ColorEndB & 0xff]
        self.c_endmax = [d.ColorEndMaxR & 0xff, d.ColorEndMaxG & 0xff, d.ColorEndMaxB & 0xff]
    def reset_dynamics(self):                                  # (+ axis / normal, force)
        d = self.d
        self.accel = d.v3("PartAccel"); self.eacc = list(self.ea); self.evel = list(self.ev)
        if self.has_axis:
            self.axis = [d.AxisX, d.AxisY, d.AxisZ]
            if self.has_normal: self.normal = [d.NormalX, d.NormalY, d.NormalZ]
        if self.has_force:
            Mi = inverse_rows(self.world); f = d.v3("WorldForce")
            self.force = [f32(F(f[2]) * F(Mi[8 + c]) + F(f[1]) * F(Mi[4 + c]) + F(Mi[c]) * F(f[0])) for c in range(3)]
        else: self.force = [0.0, 0.0, 0.0]
    def set_matrix(self, M):
        self.local = list(M)
        if self.parent is None: self.world = list(M)
        self.reset_dynamics()
    def orient(self, target):                                  # OrientEmitter
        if not self.d.OrientEmitter: return
        p = self.local[12:15]
        dv = norm_x87(sub(target, p)); ref = self.local[8:11]
        r0 = cross(dv, ref); r2 = cross(r0, dv)
        M = [*r0, 0, *dv, 0, *r2, 0, *p, 1.0]
        M = orthonormal(M)
        self.local = M
        if self.parent is None: self.world = list(M)
        self.reset_dynamics()
    def stop(self):
        self.emitting = False; self.t_stop = self.m.clock
    def update(self, step):
        self.updated, self.rupdated = True, False
        d = self.d
        self.a2 = f32(F(step) + F(self.a2))
        if not self.alive: return
        life = f32(F(d.PartLifetime) * F(VB))
        a0 = self.a0
        self.a1 = f32(F(self.a1) + F(step))
        if f32(F(self.a1) - F(a0)) > life:
            n = (cdiv(cvtt(step), d.EmitDelay)[0] + 1) * d.EmitDelay
            self.a0 = f32(F(float(n)) + F(a0))
            k = cdiv(cvtt(F(self.a0) - F(a0)), d.EmitDelay)[0]
            self.seed = skip(self.seed, d.EmitRate * k)
        if self.emitting:
            if d.SysLifetime != 0.0:
                lim = f32(float(F(VB)) * float(F(d.SysLifetime)) + float(F(self.t_start)))
                if not (self.m.clock < lim): self.stop()
            return
        if self.a0 > self.t_stop: self.a0 = a0
        if self.m.clock > float(F(life)) + float(F(self.a0)): self.kill()
    def kill(self):                                            # (released to the pool)
        if not self.auto: self.alive = False
        self.m.release(self)
    def bounds(self):                                          # (local box; the emitter motion is 0)
        if self.bbox_done: return
        d = self.d; L = d.PartLifetime; L2 = f32(F(L) * F(L))
        A = add(self.force, self.accel)
        vmn, vmx = d.v3("VelMin"), d.v3("VelMax")
        mn = [f32(F(vmn[i]) * F(L) + F(A[i]) * F(L2)) for i in range(3)]
        mx = [f32(F(vmx[i]) * F(L) + F(A[i]) * F(L2)) for i in range(3)]
        cmin, cmax = [0.0] * 3, [0.0] * 3
        for i in range(3):
            if abs(A[i]) > f32(9.999999747378752e-06):
                inv = f32(F(1.0) / F(A[i]))
                for v in (vmn[i], vmx[i]):
                    t = f32(F(inv) * F(v) * F(-0.5))
                    if 0.0 < t < L:
                        p = f32(F(t) * F(t) * F(A[i]) + F(t) * F(v))
                        cmin[i] = min(cmin[i], p); cmax[i] = max(cmax[i], p)
            mn[i] = min(mn[i], cmin[i]); mx[i] = max(mx[i], cmax[i])
        mn = add(mn, d.v3("LocMin")); mx = add(mx, d.v3("LocMax"))
        s = max(d.SizeMaxHeight, d.SizeMaxWidth); s = f32(F(s) * F(0.5))
        if d.SizeEndScale > 1.0: s = f32(F(s) * F(d.SizeEndScale))
        self.bmin = [f32(F(x) - F(s)) for x in mn]; self.bmax = [f32(F(x) + F(s)) for x in mx]
        self.bcen = [f32(F(a) + (F(b) - F(a)) * F(0.5)) for a, b in zip(self.bmin, self.bmax)]
        self.bbox_done = True
    def render_update(self):                                   # returns False when the system died
        self.rupdated = True
        if self.parent is not None:                            # mode 3: local x parent's joint world
            P = self.parent()
            if P is not None: self.world = matmul(self.local, P)
        if self.must_visible:
            if self.vis_count != 0: self.kill(); return False
            self.vis_count += 1
        if self.alive: self.bounds()
        return True
    def drawable(self):
        return self.updated and self.rupdated and self.alive and self.a0 <= self.a1

def orthonormal(M):                                            # (rows 0..2)
    r0 = norm_x87(M[0:3])
    dd = f32(F(M[4]) * F(r0[0]) + F(r0[1]) * F(M[5]) + F(r0[2]) * F(M[6]))
    r1 = norm_x87([f32(F(M[4 + i]) - F(r0[i]) * F(dd)) for i in range(3)])
    d0 = f32(F(M[8]) * F(r0[0]) + F(r0[1]) * F(M[9]) + F(r0[2]) * F(M[10]))
    d1 = f32(F(r1[0]) * F(M[8]) + F(r1[1]) * F(M[9]) + F(r1[2]) * F(M[10]))
    r2 = norm_x87([f32(F(M[8 + i]) - F(r0[i]) * F(d0) - F(r1[i]) * F(d1)) for i in range(3)])
    return [*r0, 0, *r1, 0, *r2, 0, *M[12:15], 1.0]

def matmul(A, B):
    return [f32(sum(float(F(A[4 * r + k])) * float(F(B[4 * k + c])) for k in range(4))) for r in range(4) for c in range(4)]

def lcg(s): return (s * 0x41c64e6d + 0x3039) & U32
def skip(seed, n):                                             # 11 draws per particle
    for _ in range(n * 11): seed = lcg(seed)
    return seed

class Manager:
    POOL = 128
    def __init__(self, defs, rand):
        self.defs, self.rand = defs, rand
        self.clock = 0.0
        self.used = []                                         # newest first (pushes at the head)
    def create(self, crc_, first_person=False):                # (kind 0: sprite)
        d = self.defs.get(crc_)
        if d is None: return None
        free = self.POOL - len(self.used)
        if not ((d.Priority > 0 and free >= 0 and free > 0) or (d.Priority >= 0 and free > 9)): return None
        s = System(self, d)
        if first_person: s.fp_only = True; s.bucket = 0x20
        self.used.insert(0, s)
        return s
    def release(self, s):
        if s in self.used: self.used.remove(s)
    def update(self, step):
        for s in list(self.used): s.update(step)
    def advance(self, step):
        self.clock = f32(F(self.clock) + F(step))
        if self.clock > 2097152.0:
            self.clock = 0.0
            for s in self.used: s.t_stop = s.t_start = s.a2 = s.a1 = s.a0 = 0.0

class Camera:
    """the camera's world rows as the engine's camera object returns them: row 0 (right), row 1
    (forward), row 2 (up), position; fog = (start, end) or None"""
    def __init__(self, right, fwd, up, pos, fog=None):
        self.r, self.f, self.u, self.p, self.fog = right, fwd, up, pos, fog

def draw(s, cam):
    """: the system's quads [(4 local positions, ARGB, 4 uvs)]"""
    d = s.d; out = []
    W = s.world
    cw = xform(s.bcen, W); dv = sub(cw, cam.p)
    dist2 = f32(F(dv[0]) * F(dv[0]) + F(dv[1]) * F(dv[1]) + F(dv[2]) * F(dv[2]))
    R, U, A = cam.r, cam.u, cam.f                            
    if s.has_axis:
        ax = s.axis
        if s.has_normal:
            nm = s.normal
            R = cross(ax, nm); U = list(ax); A = cross(R, ax)
        else:
            c = cross(ax, dv)
            L = math.sqrt(float(F(c[0]) * F(c[0])) + float(F(c[1]) * F(c[1])) + float(F(c[2]) * F(c[2])))
            if 9.999999974752427e-07 > L:
                R = list(cam.r); U = list(cam.f); A = cross(R, U)
            else:
                R = c; U = list(ax); A = cross(c, ax)
        R, U, A = norm_x87(R), norm_x87(U), norm_x87(A)
        Rl, Ul, Al = R, U, A
    else:
        Rl, Ul, Al = mdot_rows(W, R), mdot_rows(W, U), mdot_rows(W, A)
    fogk = 1.0
    if not d.DisableFog and cam.fog:
        st, en = cam.fog                                       # (linear fog of the render context)
        dd = f32(math.sqrt(dist2))
        fr = f32((F(dd) - F(st)) / (F(en) - F(st)))
        if fr > 0.0:
            fr = min(fr, 1.0)
            fogk = min(f32(F(F(1.0) - F(fr)) * F(5.0)), 1.0)
    thr = 5
    k = F(fogk) * F(1.9921875)
    a_s = f32(F(F(float(d.AlphaStart)) * F(fogk)) * F(1.9921875)); a_smax = f32(F(F(float(d.AlphaStartMax)) * F(fogk)) * F(1.9921875))
    a_e = f32(F(F(float(d.AlphaEnd)) * F(fogk)) * F(1.9921875))
    if cvt(a_smax) < 7: thr = 3
    wmin, hmin, wmax, hmax = d.SizeMinWidth, d.SizeMinHeight, d.SizeMaxWidth, d.SizeMaxHeight
    if s.has_normal: wmin, hmin, wmax, hmax = (f32(F(x) * F(0.75)) for x in (wmin, hmin, wmax, hmax))
    sx = f32(F(d.SizeEndScale) - F(1.0)); sy = f32(F(d.SizeEndScaleY) - F(1.0))
    wmin3 = f32(F(wmin) * F(3.75)); wrng = f32(F(wmax) * F(3.75) - F(wmin3))
    hmin3 = f32(F(F(hmin) * F(3.75)) * F(0.699999988079071)); hrng = f32(F(F(hmax) * F(3.75)) * F(0.699999988079071) - F(hmin3))
    spin0 = f32(F(F(d.SpinMinRPS) * F(d.PartLifetime)) * F(3.1415927410125732))
    spinr = f32(F(F(d.SpinMaxRPS) * F(d.PartLifetime)) * F(3.1415927410125732) - F(spin0))
    cs = [float(x) for x in s.c_start] + [a_s]; csr = [float(b - a) for a, b in zip(s.c_start, s.c_startmax)] + [f32(F(a_smax) - F(a_s))]
    ce = [float(x) for x in s.c_end] + [a_e]; cer = [float(b - a) for a, b in zip(s.c_end, s.c_endmax)] + [0.0]
    # the irradiance-lit colours replace the bytes when a volume has been entered (not in the harness)
    locmin = d.v3("LocMin"); locr = sub(d.v3("LocMax"), locmin); velmin = d.v3("VelMin"); velr = sub(d.v3("VelMax"), velmin)
    acc = add(s.accel, s.force)
    life_vb = f32(F(d.PartLifetime) * F(VB))
    age = f32(F(F(s.a2) - F(s.a0)) * F(SIXTY_INV))
    dage = f32(F(float(d.EmitDelay)) * F(-0.01666666753590107))
    inv = f32(F(1.0) / F(life_vb))
    nage = f32(F(inv) * (F(s.a2) - F(s.a0)))
    dnage = f32(F(0.0) - F(inv) * F(float(d.EmitDelay)))
    te = f32((F(s.a0) - F(s.t_start)) * F(SIXTY_INV)); dte = f32(F(float(d.EmitDelay)) * F(SIXTY_INV))
    uvt, H, V, N, uvtype = 0.0, 1, 1, 1, 1
    if s.indexed or s.has_axis:
        uvtype, rate, H, V = d.IndexUVType, d.UVAnimRate, d.HorizCount, d.VertCount
        if s.has_axis:
            if not (1 <= uvtype <= 3): uvtype = 1
            H, V = max(H, 1), max(V, 1)
            if rate == 0.0: rate = 3000.0
        N = H * V
        uvt = f32((F(s.a2) - F(s.a0)) / F(F(rate) * F(10.0)))
    end = s.a1
    if not s.emitting and end > s.t_stop: end = s.t_stop
    seed = s.seed
    def rnd():
        nonlocal seed
        seed = lcg(seed); return seed & 0x7fffffff
    slot = cvt(s.a0) + 1
    while float(F(float(slot))) <= end:
        age2 = f32(F(age) * F(age))
        accterm = [f32(F(age2) * F(acc[i])) for i in range(3)]
        te2 = f32(F(te) * F(te))
        emit = [f32(F(s.evel[i]) * F(te) + F(te2) * F(s.eacc[i])) for i in range(3)]
        sclx = f32((F(nage) * F(sx) + F(1.0)) * F(0.5)); scly = f32((F(nage) * F(sy) + F(1.0)) * F(0.5))
        fade = 1.0
        if s.fades:
            if d.FadeInStop > nage: fade = f32(F(s.fa) * F(nage))
            elif nage > d.FadeOutStart: fade = f32(F(s.fb) * F(nage) + F(s.fc))
        for _ in range(d.EmitRate):
            r1 = f32(F(rnd()) * F(R31)); r2 = f32(F(rnd()) * F(R31))
            c0 = [f32(F(cs[i]) + F(csr[i]) * F(r1)) for i in range(4)]
            c1 = [f32(F(ce[i]) + F(cer[i]) * F(r2)) for i in range(4)]
            col = [f32((F(c1[i]) - F(c0[i])) * F(nage) + F(c0[i])) for i in range(4)]
            col[3] = f32(F(col[3]) * F(fade))
            loc = [f32(float(rnd()) * R31 * float(F(locr[i]))) for i in range(3)]   # (x87 products)
            loc = [f32(F(loc[i]) + F(locmin[i])) for i in range(3)]
            vel = [f32(float(rnd()) * R31 * float(F(velr[i]))) for i in range(3)]
            vel = [f32(F(vel[i]) + F(velmin[i])) for i in range(3)]
            rs = f32(float(rnd()) * R31 * 0.5)
            w = f32(F(rs) * F(wrng) + F(wmin3)); h = f32(F(rs) * F(hrng) + F(hmin3))
            ang = f32(((float(rnd()) * R31) * float(F(spinr)) + float(F(spin0))) * float(F(nage)))
            r3 = f32(float(rnd()) * R31)
            uvoff = 0.0
            if s.indexed and uvtype in (2, 3): uvoff = f32(math.floor((float(F(float(V))) * float(F(float(H))) - 1.0) * float(F(r3))))
            if cvt(col[3]) <= thr: continue
            pos = [f32(F(emit[i]) + F(F(accterm[i]) + F(F(vel[i]) * F(age)) + F(loc[i]))) for i in range(3)]
            if not s.spin:
                k1 = f32(F(w) * F(sclx)); k2 = f32(F(h) * F(scly))
                Rv = [f32(F(Rl[i]) * F(k1)) for i in range(3)]; Uv = [f32(F(Ul[i]) * F(k2)) for i in range(3)]
            else:
                M = rot_axis(Al, ang)
                k1 = f32(F(w) * F(sclx)); k2 = f32(F(h) * F(scly))
                Rv = [f32(F(x) * F(k1)) for x in rowmul(Rl, M)]; Uv = [f32(F(x) * F(k2)) for x in rowmul(Ul, M)]
            u0, v0, u1, v1 = 0.0, 0.0, 1.0, 1.0
            if s.indexed:
                if uvtype == 1: idx = cvtt(F(float(N)) * F(uvt))
                elif 1 < uvtype <= 3: idx = cvtt(F(F(float(N)) * F(uvt)) + F(uvoff))
                else: idx = 0
                q = cdiv(idx, N)[1]; row, col_ = cdiv(q, H)
                du, dv_ = f32(F(1.0) / F(float(H))), f32(F(1.0) / F(float(V)))
                u0 = f32(F(float(col_)) * F(du)); v0 = f32(F(float(row)) * F(dv_)); u1 = f32(F(du) + F(u0)); v1 = f32(F(dv_) + F(v0))
            q0 = [f32(F(Uv[i]) + (F(pos[i]) - F(Rv[i]))) for i in range(3)]
            q1 = [f32(F(Uv[i]) + (F(Rv[i]) + F(pos[i]))) for i in range(3)]
            q2 = [f32((F(Rv[i]) + F(pos[i])) - F(Uv[i])) for i in range(3)]
            q3 = [f32((F(pos[i]) - F(Rv[i])) - F(Uv[i])) for i in range(3)]
            rgb = [min(f32(F(col[i]) * F(2.0)), 255.0) for i in range(3)]
            argb = (cvt(col[3]) & 0xff) << 24 | (cvt(rgb[0]) & 0xff) << 16 | (cvt(rgb[1]) & 0xff) << 8 | (cvt(rgb[2]) & 0xff)
            out.append(((q0, q1, q2, q3), argb, ((u0, v0), (u1, v0), (u1, v1), (u0, v1))))
        age = f32(F(dage) + F(age)); nage = f32(F(dnage) + F(nage)); te = f32(F(dte) + F(te))
        slot += d.EmitDelay
    return out

def cvt(x):        # the x86's rounding: nearest even; NaN and out-of-range give the "integer indefinite" 0x80000000
    x = F(x)
    if not np.isfinite(x) or not (-2147483648.0 <= float(x) < 2147483648.0): return -2147483648
    return int(np.rint(x))
def cvtt(x):       # the x86's truncation
    x = F(x)
    if not np.isfinite(x) or not (-2147483648.0 < float(x) < 2147483648.0): return -2147483648
    return int(x)

def cdiv(a, b):   # x86 idiv (truncates toward zero)
    q = abs(a) // abs(b); q = q if (a >= 0) == (b >= 0) else -q
    return q, a - q * b

def key_of(s, cam):  # |world position - camera|^2 + DepthBias, compared as uint32
    p = s.world[12:15]; dv = sub(p, cam.p)
    k = f32(F(dv[0]) * F(dv[0]) + F(dv[1]) * F(dv[1]) + F(dv[2]) * F(dv[2]) + F(s.d.DepthBias))
    return bits(k)

class Heap:          # the bucket's std::push_heap / pop_heap on (key, 0)
    def __init__(self): self.a = []
    def push(self, item):
        a = self.a; a.append(item); h = len(a) - 1
        while h > 0:
            p = (h - 1) // 2
            if not (a[p][0] < item[0]): break
            a[h] = a[p]; h = p
        a[h] = item
    def pop(self):
        a = self.a; top = a[0]; val = a[-1]; n = len(a) - 1
        h, c = 0, 2
        while c < n:
            if a[c][0] < a[c - 1][0]: c -= 1
            a[h] = a[c]; h = c; c = 2 * c + 2
        if c == n: a[h] = a[n - 1]; h = n - 1
        while h > 0:
            p = (h - 1) // 2
            if not (a[p][0] < val[0]): break
            a[h] = a[p]; h = p
        if n: a[h] = val
        a.pop(); return top

def frame_draw(mgr, cam, visible=lambda s: True):
    """one frame's render: render update of every system, the visible ones into their buckets, buckets in order"""
    heaps = {}
    for s in list(mgr.used):
        if not s.render_update(): continue
        if not s.alive or not visible(s): continue                # (bit 0x01, first person, frustum)
        if not (s.updated and s.rupdated): continue
        if s.vis_count: s.vis_count -= 1
        if s.a0 <= s.a1: heaps.setdefault(s.bucket, Heap()).push((key_of(s, cam), s))
    out = []
    for b in sorted(heaps):
        h = heaps[b]
        while h.a: k, s = h.pop(); out.append((b, s, draw(s, cam)))
    return out

def harness(level_dir, names):
    """the parttest scenario: each definition created alone at a fixed matrix, 120 frames of 2 v-blanks"""
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import viv
    b = open(os.path.join(level_dir, "level.viv"), "rb").read()
    files = {n: b[o:o + s] for n, o, s in viv.read_entries(b)}
    raw = lfc_particles(files["levelfile.lfc"])
    defs = {t: Def(a) for t, a in raw.items()}
    M = [0.0, 1.0, 0.0, 0, -1.0, 0.0, 0.0, 0, 0.0, 0.0, 1.0, 0, 3.0, 4.0, 1.5, 1.0]
    cam = Camera([1.0, 0, 0], [0, 1.0, 0], [0, 0, 1.0], [0.5, -6.0, 1.7], (20.0, 60.0))
    order = sorted(defs) if not names else [crc(n) for n in names]
    for t in order:
        if t not in defs: continue
        state = [0x12345]
        def rand():
            state[0] = lcg(state[0]); return state[0]
        mgr = Manager(defs, rand)
        s = mgr.create(t); s.set_matrix(M)
        s.orient([0.5, -6.0, 0.0])
        print(f"def {t:08x} {defs[t].texture} rt {defs[t].RenderType}")
        for f in range(120):
            mgr.update(2.0); mgr.advance(2.0)
            fr = frame_draw(mgr, cam)
            n = 0; h = 0
            for b_, s_, quads in fr:
                for q, argb, uv in quads:
                    n += 1
                    for p in q:
                        for x in p: h = (h * 31 + bits(x)) & U32
                    h = (h * 31 + argb) & U32
                    for u in uv:
                        for x in u: h = (h * 31 + bits(x)) & U32
            if f % 10 == 9 or n: print(f"  f{f} n {n} h {h:08x}{'' if mgr.used else ' dead'}")
            if not mgr.used: break

if __name__ == "__main__":
    harness(sys.argv[1], sys.argv[2:])
