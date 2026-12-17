#!/usr/bin/env python3
"""For Jump to Next Checkpoint: every campaign save point's PlayerStart, the
ArenaTriggers / AirlockTriggers whose volume holds it, and the compartments (.cdb) with a floor under it.
    ckjumpsurvey.py [DATA/1 dir]"""
import sys, os, struct, zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np
import viv, cdb, bpd, lfc
import script as S
N = lfc.names()

ROOT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "GoldenEye Rogue Agent", "DATA", "1")

def inside(L, o, p):
    v = S.volume(L, o)
    if not v: return False
    d = [p[k] - o["pos"][k] for k in range(3)]
    t = v[0]
    if t == 0: return d[0] ** 2 + d[1] ** 2 + d[2] ** 2 <= v[1] ** 2
    if t == 1: return d[0] ** 2 + d[1] ** 2 <= v[1] ** 2 and d[2] <= v[3] and v[2] <= d[2]
    if t == 2:
        R = o["rot"]
        for a in range(3):
            l = R[a * 3] * d[0] + R[a * 3 + 1] * d[1] + R[a * 3 + 2] * d[2]
            if abs(l) > abs(v[4][a]): return False
        return True
    return False

def floor_z(V, secs, p, up=1.5, down=4.0):
    """the highest triangle under p (a vertical ray from p+up to p-down); None if none"""
    best = None
    x, y = p[0], p[1]
    for typ, T, A, bs, bo in secs:
        a, b, c = V[T[:, 0]], V[T[:, 1]], V[T[:, 2]]
        # barycentric in xy
        d = (b[:, 1] - c[:, 1]) * (a[:, 0] - c[:, 0]) + (c[:, 0] - b[:, 0]) * (a[:, 1] - c[:, 1])
        ok = np.abs(d) > 1e-12
        dd = np.where(ok, d, 1.0)
        l1 = ((b[:, 1] - c[:, 1]) * (x - c[:, 0]) + (c[:, 0] - b[:, 0]) * (y - c[:, 1])) / dd
        l2 = ((c[:, 1] - a[:, 1]) * (x - c[:, 0]) + (a[:, 0] - c[:, 0]) * (y - c[:, 1])) / dd
        l3 = 1 - l1 - l2
        m = ok & (l1 >= -1e-6) & (l2 >= -1e-6) & (l3 >= -1e-6)
        if not m.any(): continue
        z = l1 * a[:, 2] + l2 * b[:, 2] + l3 * c[:, 2]
        m &= (z <= p[2] + up) & (z >= p[2] - down)
        if m.any():
            zz = z[m].max()
            if best is None or zz > best: best = zz
    return best

def main():
    for lv in sorted(os.listdir(ROOT)):
        d = os.path.join(ROOT, lv)
        if not os.path.exists(os.path.join(d, "level.viv")) or not os.path.exists(os.path.join(d, "comp.viv")): continue
        L = S.Level(d)
        cb = open(os.path.join(d, "comp.viv"), "rb").read()
        C = {n: cb[o:o + s] for n, o, s in viv.read_entries(cb)}
        cdbs = {}
        for n, data in C.items():
            if "_C_c" in n and n.endswith(".cdb"):
                k = int(n.split("_C_c")[1].split(".")[0]); cdbs[k] = cdb.sections(data)
        objs = L.B.objs
        arenas = [o for o in objs if o["cls"] == "ArenaTrigger"]
        airs = [o for o in objs if o["cls"] == "AirlockTrigger"]
        sps = [o for o in objs if o["cls"] == "SavePoint"]
        NB = dict(N); NB.update({zlib.crc32(s.encode("latin-1")): s for s in L.B.strs})
        def is_start(o):                                   # eagl_player_start: ChildType's base name "PlayerStart"
            f = bpd.fields(L.B, o, NB).get("ChildType")
            if not f: return False
            c = f[1]
            if isinstance(c, int): c = L.B.strs[c] if 0 < c < len(L.B.strs) else ""
            if not isinstance(c, str): return False
            bn = c.replace("/", "\\").split("\\")[-1].lower()
            return bn == "playerstart" or bn.startswith("playerstart.")
        starts = [o for o in objs if is_start(o) and L.field(o, "SavePointID")]
        starts.sort(key=lambda o: 0 if L.i32(o, "ID", -1) == L.i32(o, "SavePointID") else 1)
        print("== %s  (%s)" % (lv, ", ".join(l.strip() for l in L.stream_info.splitlines() if l.strip())))
        for sp in sps:
            sid = L.i32(sp, "SavePointID", L.i32(sp, "ID", -1))
            ps = [o for o in starts if L.i32(o, "SavePointID") == sid]
            if not ps: print("  %s id %d: no PlayerStart" % (sp["name"], sid)); continue
            p = ps[0]["pos"]
            ina = ["%s(%d %d %d)" % (o["name"], L.i32(o, "Chunk1"), L.i32(o, "Chunk2"), L.i32(o, "Chunk3")) for o in arenas if inside(L, o, p)]
            inl = ["%s(%d)" % (o["name"], L.i32(o, "Chunk")) for o in airs if inside(L, o, p)]
            fl = []
            for k in sorted(cdbs):
                z = floor_z(*cdbs[k], p)
                if z is not None: fl.append("c%d@%.2f" % (k, z - p[2]))
            print("  %-22s id %2d %-20s (%7.1f %7.1f %6.1f) arena %s airlock %s floor %s" % (
                sp["name"], sid, ps[0]["name"], p[0], p[1], p[2], ina or "-", inl or "-", fl or "-"))
            fk = [int(x[1:].split("@")[0]) for x in fl]
            near = []
            for o in arenas + airs:
                q = list(o["pos"]); v = S.volume(L, o)
                if v and v[0] == 1: q[2] += (v[2] + v[3]) / 2
                on = [k for k in fk if floor_z(*cdbs[k], q, 3.0, 6.0) is not None]
                if not on: continue
                dist = sum((q[k] - p[k]) ** 2 for k in range(3)) ** 0.5
                req = (L.i32(o, "Chunk1"), L.i32(o, "Chunk2"), L.i32(o, "Chunk3")) if o["cls"] == "ArenaTrigger" else ("A", L.i32(o, "Chunk"))
                near.append((dist, o["name"], req))
            for dist, n, req in sorted(near): print("      over the floor chunk: %-28s %-14s %6.1f m" % (n, req, dist))

if __name__ == "__main__":
    main()
