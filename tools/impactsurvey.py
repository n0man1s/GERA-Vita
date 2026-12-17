"""Bullet-impact effect survey (every campaign level): the shared .cdb's material table (16-byte records
{type, flags, sound, DECAL, effect}), which materials the level's .cdb triangles use (4th u16; the shared file and the
compartments'), and what each effect CRC names: a PARTICLE / MESHPARTICLES definition,
an ImpactParticleSystemTuning (.bpd: name, up to 8 Particles), or nothing.
Usage (from the GERA folder): python3 tools/impactsurvey.py [-v]"""
import sys, os, zlib, struct, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
os.chdir(os.path.dirname(os.path.abspath(__file__)))
import viv, bpd, lfc
V = "-v" in sys.argv
ROOT = os.path.join("..", "GoldenEye Rogue Agent", "DATA", "1")
N = lfc.names(); crc = lambda s: zlib.crc32(s.encode("latin-1"))
MP, PA, OT = crc("MESHPARTICLES"), crc("PARTICLE"), crc("ObjectType")
def cstr(d, v):
    if 0 < v < len(d):
        e = d.find(b"\0", v); s = d[v:e]
        if 0 < len(s) < 120 and all(32 <= c < 127 for c in s): return s.decode()
    return None
def strip_first_dot(s):                     # after the last \ or /, cut at the first '.'
    a = s.rfind("\\"); b = s.rfind("/"); s = s[max(a, b) + 1:]
    return s.split(".")[0]
def tri_mats(d):
    h = struct.unpack_from('<8I', d, 0); ns, so = h[6], h[7]; c = collections.Counter()
    for i in range(ns):
        typ, nt, to, ao, bs, bo = struct.unpack_from('<6I', d, so + 24 * i)
        for k in range(nt): c[struct.unpack_from('<H', d, to + 8 * k + 6)[0]] += 1
    return c
tot = collections.Counter(); crcs_used = collections.Counter()
for lv in sorted(os.listdir(ROOT)):
    p = os.path.join(ROOT, lv, "level.viv")
    if not os.path.exists(p): continue
    b = open(p, "rb").read(); F = {n: b[o:o + s] for n, o, s in viv.read_entries(b)}
    L = [F[n] for n in F if n.lower().endswith("levelfile.lfc")]
    if not L: continue
    d = L[0]; objs = lfc.load(d)
    shared = None
    for ch, recs in objs:
        if ch == crc("SHAREDCOLLISION"):
            for r in recs:
                s = cstr(d, r[3])
                if s: shared = s; break
    ptypes = {r[3] for ch, recs in objs if ch == PA for r in recs if r[0] == OT}
    mtypes = {r[3] for ch, recs in objs if ch == MP for r in recs if r[0] == OT} - ptypes
    cul = {}
    for ch, recs in objs:
        if ch == MP:
            ot = [r[3] for r in recs if r[0] == OT]; cd = [r for r in recs if r[0] == crc("CullDistance")]
            if ot: cul[ot[0]] = lfc.val(d, cd[0]) if cd else None
    tun = {}
    bn = [n for n in F if n.endswith("_P.bpd")]
    if bn:
        B = bpd.Bpd(F[bn[0]])
        for o in B.objs:
            if o["cls"] != "ImpactParticleSystemTuning": continue
            nm = crc(o["name"]) if o["name"] else 0xffffffff
            parts, extra = [], []
            for h, t, off in bpd.schema(B, o["cls"]):
                w, = struct.unpack_from('<I', B.d, o["off"] + 0x3c + off)
                fname = N.get(h, hex(h))
                if fname == "Particle" and t in (13, 6) and w != 0xffffffff and w + 4 <= len(B.d):
                    n, = struct.unpack_from('<I', B.d, w)
                    for k in range(n):
                        si, = struct.unpack_from('<I', B.d, w + 4 + 4 * k)
                        parts.append(B.strs[si] if si < len(B.strs) else "?%d" % si)
                elif fname not in ("Particle",): extra.append((fname, t, w))
            if nm not in tun: tun[nm] = (o["name"], parts, extra)
    sh = F.get(shared) if shared else None
    if sh is None:
        for n in F:
            if shared and n.lower() == shared.lower(): sh = F[n]
    if sh is None: print("==", lv, "no shared .cdb", shared); continue
    n, off = struct.unpack_from('<2I', sh, 0x10)
    used = collections.Counter()
    cv = os.path.join(ROOT, lv, "comp.viv")
    CF = dict(F)
    if os.path.exists(cv):
        cb = open(cv, "rb").read(); CF.update({n: cb[o:o + s] for n, o, s in viv.read_entries(cb)})
    for nme, data in CF.items():
        if nme.lower().endswith(".cdb"):
            try: used.update(tri_mats(data))
            except Exception: pass
    print("== %s: %d materials, %d PARTICLE, %d mesh-only, %d tunings" % (lv, n, len(ptypes), len(mtypes), len(tun)))
    for m in range(n):
        typ, fl, snd, dec, eff = struct.unpack_from('<IHhII', sh, off + 16 * m)
        if not eff: kind = "-"
        elif eff in ptypes: kind = "PARTICLE"
        elif eff in mtypes: kind = "MESH(cull %s)" % cul.get(eff)
        elif eff in tun: kind = "TUNING"
        else: kind = "UNKNOWN"
        tot[kind] += 1
        if eff: crcs_used[(kind, N.get(eff, tun.get(eff, ("%#x" % eff,))[0]))] += used[m]
        if V or kind not in ("-", "PARTICLE", "TUNING"):
            print("  mat %2d type %#x flags %#x snd %d decal %#x effect %#x %s (%s) tris %d" % (m, typ, fl, snd, dec, eff, kind, N.get(eff, tun.get(eff, ("?",))[0]), used[m]))
    for nm, (name, parts, extra) in tun.items():
        bad = [q for q in parts if crc(strip_first_dot(q)) not in ptypes]
        if V or bad or len(parts) > 8 or extra:
            print("  tuning %s: %d particles %s%s%s" % (name, len(parts), parts if V else "", " NOT PARTICLE: %s" % bad if bad else "", " extra fields %s" % extra if extra else ""))
        for q in parts:
            if "." in q or "\\" in q or "/" in q: print("  tuning %s: particle name with a path / dot: %r" % (name, q))
print("== totals", dict(tot))
for (k, nm), c in sorted(crcs_used.items(), key=lambda x: -x[1])[:40]: print("  %-10s %-40s %d triangles" % (k, nm, c))
