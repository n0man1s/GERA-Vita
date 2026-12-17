"""EALA::Character animation bank reader (anim.bnk), following the engine's classes.
The bank: u16 count at +8, then {u32 hash, u32 offset} per entry from +0x0c, sorted by hash. Objects start with a
type tag = one-at-a-time hash of their class name; pointers are bank offsets
. Time keys are u16 ticks of 1/30 s."""
import struct, math

def s32(x):
    x &= 0xffffffff; return x - (1 << 32) if x & 0x80000000 else x
def oaat(s):
    """the engine's name hash: Jenkins one-at-a-time with arithmetic shifts"""
    h = 0
    for ch in s.encode("latin-1"):
        c = ch - 256 if ch > 127 else ch
        h = s32((c + h) * 0x401); h = s32(h ^ (h >> 6))
    h9 = s32(h * 9); return s32(((h9 >> 11) ^ h9) * 0x8001) & 0xffffffff

CLASSES = ["AnimationData", "KeyList", "JointList", "F1Channel", "F1Constant", "F1Cubic", "F1Linear", "F1Quant16",
           "F1Quant8", "F3Channel", "F3Constant", "F4Channel", "F4Constant", "F4SingleAxis", "F4Smallest3",
           "F4StoreXYW", "F4StoreXYZ", "F4StoreXZW", "F4StoreYZW"]
TAG = {oaat("EALA::Character::" + c): c for c in CLASSES}
TICK = 1.0 / 30
Q15 = 3.0518509447574615e-05   # 1/32767 (/58/60)
Q16 = 1.5259021893143654e-05   # 1/65535
R10 = 0.0019550342112779617    # 2/1023
R11 = 0.0009770395699888468    # 2/2047

class Bank:
    def __init__(self, b):
        self.b = b
        n, = struct.unpack_from("<H", b, 8)
        self.index = {struct.unpack_from("<I", b, 0x0c + 8 * i)[0]: struct.unpack_from("<I", b, 0x10 + 8 * i)[0] for i in range(n)}
    def u16(self, a): return struct.unpack_from("<H", self.b, a)[0]
    def s16(self, a): return struct.unpack_from("<h", self.b, a)[0]
    def u32(self, a): return struct.unpack_from("<I", self.b, a)[0]
    def f32(self, a): return struct.unpack_from("<f", self.b, a)[0]
    def cls(self, a): return TAG.get(self.u32(a))

    def keyinfo(self, kl, t):
        """KeyList: u16 count at +4, u16 tick times from +6 -> (t, key a, key b, fraction)"""
        n = self.u16(kl + 4)
        if n == 1: return (t, 0, 0, 0.0)
        times = [self.u16(kl + 6 + 2 * i) * TICK for i in range(n)]
        if t == times[-1]: return (t, n - 2, n - 1, 1.0)
        i = 0
        while i + 1 < n - 1 and not (t <= times[i + 1]): i += 1
        f = (t - times[i]) / (times[i + 1] - times[i])
        f = 0.0 if f < 0 else 1.0 if f > 1 else f
        return (t, i, i + 1, f)

    def f1(self, a, ki):
        c = self.cls(a)
        t, ia, ib, fr = ki
        lerp = lambda x, y: (y - x) * fr + x
        if c == "F1Constant": return self.f32(a + 4)
        if c == "F1Linear": return self.f32(a + 8) * t + self.f32(a + 4)
        if c == "F1Cubic": return ((self.f32(a + 4) * t + self.f32(a + 8)) * t + self.f32(a + 0xc)) * t + self.f32(a + 0x10)
        if c == "F1Channel": return lerp(self.f32(a + 8 + 4 * ia), self.f32(a + 8 + 4 * ib))
        if c == "F1Quant16":
            o, s = self.f32(a + 4), self.f32(a + 8)
            return lerp(self.u16(a + 0xe + 2 * ia) * s + o, self.u16(a + 0xe + 2 * ib) * s + o)
        if c == "F1Quant8":
            o, s = self.f32(a + 4), self.f32(a + 8)
            return lerp(self.b[a + 0xe + ia] * s + o, self.b[a + 0xe + ib] * s + o)
        raise ValueError("F1 class %s at %x" % (c, a))

    def f3(self, a, ki):
        c = self.cls(a)
        if c == "F3Constant": return (self.f32(a + 4), self.f32(a + 8), self.f32(a + 0xc))
        if c == "F3Channel": return tuple(self.f1(self.u32(a + 4 * k), ki) for k in (1, 2, 3))
        raise ValueError("F3 class %s at %x" % (c, a))

    def f4(self, a, ki):
        """quaternion (x, y, z, w)"""
        c = self.cls(a)
        t, ia, ib, fr = ki
        if c == "F4Constant": return tuple(self.s16(a + 4 + 2 * k) * Q15 for k in range(4))
        if c == "F4Channel":
            qa = tuple(self.s16(a + 6 + 8 * ia + 2 * k) * Q15 for k in range(4))
            qb = tuple(self.s16(a + 6 + 8 * ib + 2 * k) * Q15 for k in range(4))
        elif c == "F4SingleAxis":
            ax = [self.s16(a + 4 + 2 * k) * Q15 for k in range(3)]
            def one(i):
                s = self.s16(a + 0xc + 2 * i) * Q15
                return (s * ax[0], s * ax[1], s * ax[2], math.sqrt(max(0.0, 1 - s * s)))
            qa, qb = one(ia), one(ib)
        elif c == "F4Smallest3":
            rng = [self.u16(a + 4 + 2 * k) * Q16 for k in range(4)]
            def one(i):
                w = self.u32(a + 0x10 + 4 * i)
                v = [((w >> 20) & 0x3ff) * R10, ((w >> 10) & 0x3ff) * R10, (w & 0x3ff) * R10]
                big = w >> 30
                q = [0.0] * 4
                others = [k for k in range(4) if k != big]
                for k, val in zip(others, v): q[k] = val * rng[k] - rng[k]
                q[big] = math.sqrt(max(0.0, 1 - sum(q[k] ** 2 for k in others)))
                # (the engine's dropped index 0 = x, 1 = y, 2 = z, 3 = w; result kept with w >= 0)
                if q[3] < 0: q = [-x for x in q]
                return tuple(q)
            qa, qb = one(ia), one(ib)
        elif c in ("F4StoreXYW", "F4StoreXYZ", "F4StoreXZW", "F4StoreYZW"):
            rng = [self.u16(a + 4 + 2 * k) * Q16 for k in range(3)]
            stored = {"F4StoreXYW": (0, 1, 3), "F4StoreXYZ": (0, 1, 2), "F4StoreXZW": (0, 2, 3), "F4StoreYZW": (1, 2, 3)}[c]
            def one(i):
                w = self.u32(a + 0xc + 4 * i)
                v = [(w >> 22) * R10 * rng[0] - rng[0], ((w >> 11) & 0x7ff) * R11 * rng[1] - rng[1], (w & 0x7ff) * R11 * rng[2] - rng[2]]
                q = [0.0] * 4
                for k, val in zip(stored, v): q[k] = val
                miss = ({0, 1, 2, 3} - set(stored)).pop()
                q[miss] = math.sqrt(max(0.0, 1 - sum(x * x for x in v)))
                if c != "F4StoreXYZ" and q[3] < 0: q = [-x for x in q]
                return tuple(q)
            qa, qb = one(ia), one(ib)
        else:
            raise ValueError("F4 class %s at %x" % (c, a))
        return nlerp(fr, qa, qb)

    def animation(self, h):
        a = self.index[h]
        assert self.cls(a) == "AnimationData"
        return Animation(self, a)

def nlerp(t, a, b):
    """: lerp towards b (or -b when the dot product <= 0), normalised"""
    if sum(x * y for x, y in zip(a, b)) <= 0.0: q = [x - (x + y) * t for x, y in zip(a, b)]
    else: q = [(y - x) * t + x for x, y in zip(a, b)]
    n = 1.0 / math.sqrt(sum(x * x for x in q)); return tuple(x * n for x in q)

class Animation:
    """AnimationData: +8 duration (s), +0xc KeyList, +0x10 JointList, +0x14 joint count, then per joint
    {rotation F4 channel, translation F3 channel} from +0x18"""
    def __init__(self, bank, a):
        B = self.B = bank; self.a = a
        self.duration = B.f32(a + 8)
        self.keylist = B.u32(a + 0xc); jl = B.u32(a + 0x10); n = B.u32(a + 0x14)
        self.joints = [B.u32(jl + 8 + 4 * i) for i in range(B.u32(jl + 4))]
        self.chan = [(B.u32(a + 0x18 + 8 * j), B.u32(a + 0x1c + 8 * j)) for j in range(n)]
        self.times = [B.u16(self.keylist + 6 + 2 * i) * TICK for i in range(B.u16(self.keylist + 4))]
    def sample(self, t):
        """{joint hash: (quaternion xyzw, translation xyz)}"""
        ki = self.B.keyinfo(self.keylist, t)
        return {h: (self.B.f4(r, ki), self.B.f3(p, ki)) for h, (r, p) in zip(self.joints, self.chan)}

# ------------------------------------------------------------------ skeleton, pose, forward kinematics
def quat_matrix(q, p):
    """pose joint (quaternion xyzw, translation) -> 4x4 row-vector matrix, as the original builds it"""
    x, y, z, w = q
    return [[1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0.0],
            [2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 0.0],
            [2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0.0],
            [p[0], p[1], p[2], 1.0]]

def matmul(a, b):
    return [[sum(a[i][k] * b[k][j] for k in range(4)) for j in range(4)] for i in range(4)]

class Skeleton:
    """.skel.o: u16 count at +0x10, joint record offsets from +0x14. Record: 4x4 inverse bind matrix (row
    vectors), +0x40 name offset, +0x44 name length, +0x48 hash (CRC-32 of the name), +0x4c parent (-1 root),
    +0x50 default rotation channel (F4), +0x54 default translation channel (F3) = the rest pose (bone-local)."""
    def __init__(self, b):
        self.B = Bank.__new__(Bank); self.B.b = b; self.B.index = {}
        n = self.B.u16(0x10); self.joints = []
        for i in range(n):
            o = self.B.u32(0x14 + 4 * i)
            inv = [list(struct.unpack_from("<4f", b, o + 16 * r)) for r in range(4)]
            no, nl, h, par, cr, ct = struct.unpack_from("<IIIiII", b, o + 0x40)
            self.joints.append(dict(name=b[no:no + nl].decode("latin-1").rstrip("\0"), hash=h, parent=par,
                                    invbind=inv, rot=cr, trans=ct))
        self.index = {j["name"]: i for i, j in enumerate(self.joints)}
    def rest_pose(self):
        ki = (0.0, 0, 0, 0.0)
        return [(self.B.f4(j["rot"], ki), self.B.f3(j["trans"], ki)) for j in self.joints]
    def fk(self, pose):
        """: world[i] = local(pose[i]) x world[parent] (parents precede children)"""
        W = []
        for j, (q, p) in zip(self.joints, pose):
            L = quat_matrix(q, p)
            W.append(matmul(L, W[j["parent"]]) if j["parent"] >= 0 else L)
        return W

def qmul(a, b):
    """quaternion product as the engine writes it (x, y, z, w)"""
    ax, ay, az, aw = a; bx, by, bz, bw = b
    return (aw * bx + ax * bw + ay * bz - az * by, aw * by + ay * bw + az * bx - ax * bz,
            aw * bz + az * bw + ax * by - ay * bx, aw * bw - ax * bx - ay * by - az * bz)
def qinv(q):
    n = 1.0 / sum(c * c for c in q); return (-q[0] * n, -q[1] * n, -q[2] * n, q[3] * n)
def qrot(q, v):
    """rotate v by q with the row-vector matrix of quat_matrix"""
    M = quat_matrix(q, (0, 0, 0))
    return tuple(sum(v[k] * M[k][j] for k in range(3)) for j in range(3))

class Binding:
    """AnimationBinding: per skeleton joint the animation's channels, or the skeleton's default
    channels when the joint is not in the animation's JointList"""
    def __init__(self, anim, skel):
        self.A, self.S = anim, skel
        idx = {h: k for k, h in enumerate(anim.joints)}
        self.ch = [(anim.B, anim.chan[idx[j["hash"]]]) if j["hash"] in idx else (skel.B, (j["rot"], j["trans"]))
                   for j in skel.joints]
    def sample(self, t):
        """: clamp t to the duration, one KeyList lookup, every joint's channels"""
        t = min(t, self.A.duration)
        ki = self.A.B.keyinfo(self.A.keylist, t)
        k0 = (0.0, 0, 0, 0.0)
        return [(B.f4(r, ki if B is self.A.B else k0), B.f3(p, ki if B is self.A.B else k0)) for B, (r, p) in self.ch]

class Playback:
    """EALA::Character Playback (AnimationOperation at runtime;, Advance, Evaluate).
    loops < 1 = forever. The root joint's local transform is replaced by its motion since the last Evaluate."""
    def __init__(self, binding, start=0.0, loops=1):
        self.b = binding; D = binding.A.duration
        self.elapsed = start; self.time = start; self.prev = start
        self.end = D * loops if loops >= 1 else float("inf")
        q0, p0 = binding.sample(start)[0]
        self.root_p, self.root_q = p0, q0
    def done(self):            # (returns 0 when finished)
        return self.end != float("inf") and self.end <= self.elapsed + 1e-6
    def advance(self, dt):
        D = self.b.A.duration
        el = self.elapsed + dt; t = self.time + dt
        self.elapsed = el
        if self.end <= el:
            self.elapsed = self.end; t = D
        wrapped = False
        while D < t: t -= D; wrapped = True
        self.time = t
        return wrapped
    def evaluate(self):
        """pose for the current time, root replaced by (dq, dp): motion since the previous evaluate"""
        pose = self.b.sample(self.time)
        q, p = pose[0]
        if self.time >= self.prev:
            dp = tuple(a - b for a, b in zip(p, self.root_p))
        else:                    # wrapped: (end - last) + (now - start)
            q1, p1 = self.b.sample(self.b.A.duration)[0]; q0, p0 = self.b.sample(0.0)[0]
            dp = tuple((e - l) + (n - s) for e, l, n, s in zip(p1, self.root_p, p, p0))
        dq = qmul(qinv(self.root_q), q)
        dp = qrot(qinv(self.root_q), dp)
        pose[0] = (dq, dp)
        self.root_q, self.root_p, self.prev = q, p, self.time
        return pose

# ------------------------------------------------------------------ .aso: animation state objects
ASO_CLASSES = ["AnimationOperation", "CompoundOperation", "SequenceOperator", "SimpleOperand", "MessageOperation",
               "RandomOperator", "SelectionOperator", "LinearBlendOperator", "MatrixBlendOperator",
               "TransitionOperation", "ScriptOperation"]
ASO_TAG = {oaat("EALA::Character::" + c): c for c in ASO_CLASSES}

def aso(b):
    """{entry name: node}. Header: u32 count at +0x24, then entry offsets; entry = {u32 ?, node offset, name
    offset, ?}. Nodes: AnimationOperation {+4 min loops, +8 max loops, +0xc start time, +0x10 animation hash,
    +0x14 sync block, +0x2c u16 event count, events from +0x2e}; CompoundOperation {+4 count, +8 operator,
    +0xc.. operand offsets}; SimpleOperand {+4 node}; MessageOperation {+4 message name}."""
    u32 = lambda a: struct.unpack_from("<I", b, a)[0]
    def node(a):
        c = ASO_TAG.get(u32(a))
        if c == "AnimationOperation":
            return dict(op=c, loops=(s32(u32(a + 4)), s32(u32(a + 8))), start=struct.unpack_from("<f", b, a + 0xc)[0],
                        anim=u32(a + 0x10), events=struct.unpack_from("<H", b, a + 0x2c)[0],
                        ev=[struct.unpack_from("<HHI", b, a + 0x2e + 12 * i) for i in range(struct.unpack_from("<H", b, a + 0x2c)[0])
                            if a + 0x2e + 12 * i + 12 <= len(b)])   # timed events {frame (1/30 s), type, value}
        if c == "CompoundOperation":
            n = u32(a + 4)
            return dict(op=c, operator=ASO_TAG.get(u32(u32(a + 8))), operands=[node(u32(a + 0xc + 4 * i)) for i in range(n)])
        if c == "SimpleOperand": return node(u32(a + 4))
        if c == "MessageOperation": return dict(op=c, message=b[a + 4:b.index(b"\0", a + 4)].decode("latin-1"))
        return dict(op=c or hex(u32(a)))
    out = {}
    for i in range(u32(0x24)):
        e = u32(0x28 + 4 * i)
        name = b[u32(e + 8):b.index(b"\0", u32(e + 8))].decode("latin-1")
        out[name] = node(u32(e + 4))
    return out
