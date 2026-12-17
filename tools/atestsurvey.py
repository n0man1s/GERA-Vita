#!/usr/bin/env python3
"""Alpha-test survey of a level's compartment meshes (GPU: which draws need `discard`).

  atestsurvey.py <comp.viv> [more comp.viv ...]

Per mesh: the GeoPrimState alpha test (on / off, ref), the stage-0 texture's minimum alpha over its whole mip chain
(DXT1 punch-through, DXT3 / DXT5 alpha, P8 palette entries used, ARGB, A8), and the minimum vertex alpha. A mesh whose
test is on but whose minimum (texture alpha x vertex alpha) is above the reference by a margin can never fail the test,
so its draw needs no discard. Weighted by triangle count and world-space area.
"""
import struct, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import eagl
from viv import read_entries


def level_bytes(typ, w, h):
    return eagl.level_size(typ, w, h)


def min_alpha_level(typ, w, h, px, pal):
    """minimum alpha (0..255) of one mip level"""
    if typ == 0x60:                                   # DXT1: 3-colour blocks (c0 <= c1) have a transparent index 3
        mn = 255
        for o in range(0, len(px), 8):
            c0, c1, bits = struct.unpack_from("<HHI", px, o)
            if c0 <= c1:
                for i in range(16):
                    if (bits >> (2 * i)) & 3 == 3: return 0
        return mn
    if typ == 0x61:                                   # DXT3: explicit 4-bit alpha
        mn = 255
        for o in range(0, len(px), 16):
            a = int.from_bytes(px[o:o + 8], "little")
            for i in range(16): mn = min(mn, ((a >> (4 * i)) & 15) * 17)
        return mn
    if typ == 0x62:                                   # DXT5: interpolated alpha, minimum over the indices used
        mn = 255
        for o in range(0, len(px), 16):
            a0, a1 = px[o], px[o + 1]
            if a0 > a1: tab = [a0, a1] + [((6 - i) * a0 + (1 + i) * a1) // 7 for i in range(6)]
            else: tab = [a0, a1] + [((4 - i) * a0 + (1 + i) * a1) // 5 for i in range(4)] + [0, 255]
            idx = int.from_bytes(px[o + 2:o + 8], "little")
            for i in range(16): mn = min(mn, tab[(idx >> (3 * i)) & 7])
        return mn
    if typ == 0x7B:                                   # P8: the palette entries used
        return min(pal[p * 4 + 3] for p in set(px))
    if typ == 0x7D:
        return min(px[3::4])
    if typ == 0x64:
        return min(px)
    return None


def texture_min_alpha(packs):
    out = {}
    for pack in packs:
        for name, typ, w, h, px, pal in eagl.shpx_images(pack, with_mips=True):
            if px is None: continue
            mn, o, lv = 255, 0, 0
            while o < len(px):
                lw, lh = max(w >> lv, 1), max(h >> lv, 1)
                n = level_bytes(typ, lw, lh)
                m = min_alpha_level(typ, lw, lh, px[o:o + n], pal)
                if m is None: mn = None; break
                mn = min(mn, m); o += n; lv += 1
            out[name] = mn
    return out


def tri_area(p, q, r):
    ux, uy, uz = q[0] - p[0], q[1] - p[1], q[2] - p[2]
    vx, vy, vz = r[0] - p[0], r[1] - p[1], r[2] - p[2]
    cx, cy, cz = uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx
    return 0.5 * (cx * cx + cy * cy + cz * cz) ** 0.5


# the fragment programs' alpha: which stage-0 alpha feeds the test (None: the vertex alpha alone; "one": 1.0)
FAMILY_ALPHA = {"Texture1": "tv", "Texture1Lightmap": "tv", "Texture1Envmap": "tv", "Texture2": "tv",
                "Falloff_Texture1": "tv", "Falloff_Texture2": "tv", "Texture2Lightmap": "t", "Color": "v"}

MARGIN = 2  # of 255


def survey(path):
    b = open(path, "rb").read()
    files = {n: b[o:o + s] for n, o, s in read_entries(b)}
    cpts = sorted(n for n in files if n.endswith(".cpt"))
    tmin = texture_min_alpha([eagl.compartment_textures(files[n]) for n in cpts])
    cat = {}
    fam_unknown = set()
    for name in cpts:
        for m in eagl.parse_compartment(files[name], files[name[:-4] + ".rtc"]):
            st = m.state
            tris = [(m.indices[i], m.indices[i + 1], m.indices[i + 2]) for i in range(len(m.indices) - 2)]
            tris = [t for t in tris if len(set(t)) == 3]
            area = sum(tri_area(m.pos[a], m.pos[b2], m.pos[c]) for a, b2, c in tris)
            va = min(struct.unpack_from("<%dI" % m.count, m.color)) if False else None
            vmin = min(m.color[i * 4 + 3] for i in range(m.count))
            how = FAMILY_ALPHA.get(m.family)
            if how is None: fam_unknown.add(m.family)
            ta = tmin.get(m.texture) if m.texture else None
            known = how is not None and not ("t" in how and ta is None)
            ia = (ta if "t" in how else 255) * (vmin if "v" in how else 255) if known else 0   # alpha x 255^2
            one = known and ia == 255 * 255
            if not st["atest"]: k = "test off"
            elif not known: k = "test on, unknown"
            else: k = "test on, never fails" if ia >= (st["aref"] + MARGIN) * 255 else "test on, can fail"
            # SRCALPHA / INVSRCALPHA with the alpha exactly 1 everywhere (and a test that passes it): the blend is
            # a copy, so the draw is opaque
            as_opaque = (st["blend"] and (st["src"], st["dst"], st["eq"]) == (0x302, 0x303, 0x8006) and one
                         and (not st["atest"] or st["aref"] < 254))
            k = ("blend->opaque " if as_opaque else "blend         " if st["blend"] else "opaque        ") + k
            c = cat.setdefault(k, [0, 0, 0.0])
            c[0] += 1; c[1] += len(tris); c[2] += area
    return cat, fam_unknown


if __name__ == "__main__":
    for p in sys.argv[1:]:
        cat, unk = survey(p)
        tm, tt, ta = (sum(c[i] for c in cat.values()) for i in range(3))
        print(p)
        for k in sorted(cat):
            c = cat[k]
            print(f"  {k:32s} meshes {c[0]:5d} ({100 * c[0] / tm:5.1f}%)  tris {c[1]:7d} ({100 * c[1] / tt:5.1f}%)"
                  f"  area {100 * c[2] / ta:5.1f}%")
        if unk: print("  families not modelled:", sorted(unk))
