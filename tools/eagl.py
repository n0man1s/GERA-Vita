#!/usr/bin/env python3
"""Reference reader for EAGL (GoldenEye: Rogue Agent, Xbox) models and SHPX textures.

Reads the user's own game files. Used to check format findings before they go into the
Vita loader (port/src/eagl_*.c).

  eagl.py check <level.viv>        parse every model and texture in a level archive
  eagl.py check-comp <comp.viv>    parse every compartment (.cpt + .rtc) in a level
"""
import re, struct, sys, os
sys.path.insert(0, os.path.dirname(__file__))
from viv import read_entries

# ---------------------------------------------------------------- ELF model objects
class ElfObject:
    """Data-only ELF32 relocatable: .data + .symtab + .rel.data (R_MIPS_32 only)."""
    def __init__(self, b):
        assert b[:4] == b"\x7fELF", "not ELF"
        shoff, = struct.unpack_from("<I", b, 0x20)
        shnum, shstrndx = struct.unpack_from("<HH", b, 0x30)
        secs = [struct.unpack_from("<10I", b, shoff + i * 40) for i in range(shnum)]
        def cstr(sec, o):
            s = secs[sec][4] + o
            return b[s:b.index(b"\0", s)].decode("latin-1")
        names = [cstr(shstrndx, s[0]) for s in secs]
        sec = dict(zip(names, secs))
        d = sec[".data"]; self.data = bytes(b[d[4]:d[4] + d[5]])
        st, stri = sec[".symtab"], names.index(".strtab")
        self.syms = []
        for i in range(st[5] // 16):
            nm, val, sz, info, oth, shn = struct.unpack_from("<IIIBBH", b, st[4] + i * 16)
            self.syms.append((cstr(stri, nm), val, info & 15, shn))
        r = sec[".rel.data"]
        self.rels = {}
        for i in range(r[5] // 8):
            off, info = struct.unpack_from("<II", b, r[4] + i * 8)
            assert info & 0xFF == 2, "only R_MIPS_32 expected"
            self.rels[off] = info >> 8

    def u32(self, o): return struct.unpack_from("<I", self.data, o)[0]
    def target(self, o):
        """(symbol name or None for a .data pointer, value) for a relocated word."""
        s = self.syms[self.rels[o]]
        return (None if s[2] == 3 else s[0]), self.u32(o)

class Submesh:
    pass

def parse_model(b):
    """Return submeshes: one per render method (__RM), with its 5 vertex streams."""
    o = ElfObject(b)
    vbs, rms = {}, {}
    for name, val, typ, shn in o.syms:
        m = re.match(r"__VB:::__GPvb_(\d+)_(\d+)_", name)
        if m: vbs.setdefault(int(m.group(2)), []).append((int(m.group(1)), val))
        m = re.match(r"__RM:::__GP_RM_.*_(\d+)$", name)
        if m: rms[int(m.group(1))] = val
    out = []
    for k in sorted(vbs):
        sm = Submesh(); sm.index = k; sm.streams = []
        for _, hdr in sorted(vbs[k]):
            # header: end ptr, byte size, stride, flag, start ptr
            _, size, stride, flag, start = struct.unpack_from("<5I", o.data, hdr)
            sm.streams.append((stride, o.data[start:start + size]))
        strides = tuple(s for s, _ in sm.streams)
        assert strides == (12, 8, 4, 4, 2), f"unexpected stream layout {strides}"
        sm.count = len(sm.streams[0][1]) // 12
        sm.texture = None
        rm = rms.get(k)
        if rm is not None:
            for off in range(rm, rm + 0x200, 4):
                if off in o.rels:
                    nm, _ = o.target(off)
                    m = re.search(r"SHAPENAME=([^,;]+)", nm or "")
                    if m: sm.texture = m.group(1); break
        out.append(sm)
    return out

def positions(sm): return [struct.unpack_from("<3f", sm.streams[0][1], i * 12) for i in range(sm.count)]
def uvs(sm): return [struct.unpack_from("<2f", sm.streams[1][1], i * 8) for i in range(sm.count)]
def normals(sm):
    """Packed normals: signed 11:11:10 bits (x, y, z)."""
    out = []
    for i in range(sm.count):
        w, = struct.unpack_from("<I", sm.streams[3][1], i * 4)
        sx = lambda v, n: v - (1 << n) if v >> (n - 1) else v
        out.append((sx(w & 0x7FF, 11) / 1023, sx((w >> 11) & 0x7FF, 11) / 1023, sx(w >> 22, 10) / 511))
    return out

# ---------------------------------------------------------------- SHPX textures
def unswizzle_index(x, y, w, h):
    """Xbox swizzle (Morton order over the smaller of width/height)."""
    o = bit = 0
    while w > 1 or h > 1:
        if w > 1: o |= (x & 1) << bit; bit += 1; x >>= 1; w >>= 1
        if h > 1: o |= (y & 1) << bit; bit += 1; y >>= 1; h >>= 1
    return o

def level_size(typ, w, h):
    if typ in (0x60,): return max(w, 4) * max(h, 4) // 2                 # DXT1
    if typ in (0x61, 0x62): return max(w, 4) * max(h, 4)                  # DXT3, DXT5
    return {0x7B: w * h, 0x64: w * h, 0x7D: w * h * 4}.get(typ)            # P8, A8, A8R8G8B8

def mip_count(typ, w, h, data_bytes):
    """Extra mip levels that fit an image block, allowing 0-48 bytes of trailing padding. Superseded: the header's
    u32 at +12 >> 28 is the engine's count; this guess disagrees with it on 163 of 1_3's 856 images."""
    tot, best = 0, None
    for lv in range(13):
        tot += level_size(typ, max(w >> lv, 1), max(h >> lv, 1))
        if tot > data_bytes: break
        pad = data_bytes - tot
        if pad <= 48 and pad % 16 == 0: best = lv
    return best

def shpx_images(b, with_mips=False):
    """Yield (name, type, width, height, pixel bytes, palette bytes or None).
    The pixel bytes cover the top level, or the whole mip chain with with_mips=True.
    The extra-level count is the header's u32 at +12 >> 28, as the engine reads it."""
    assert b[:4] == b"SHPX", "not SHPX"
    count, = struct.unpack_from("<I", b, 8)
    for i in range(count):
        name = b[16 + i * 8:20 + i * 8].decode("latin-1").rstrip("\0")
        off, = struct.unpack_from("<I", b, 20 + i * 8)
        typ = b[off]; nxt = int.from_bytes(b[off + 1:off + 4], "little")
        w, h = struct.unpack_from("<HH", b, off + 4)
        pal = None
        a, n = off, nxt
        while n:
            a += n
            n = int.from_bytes(b[a + 1:a + 4], "little")
            if b[a] == 0x2A: pal = b[a + 16:a + 16 + 1024]
        size = level_size(typ, w, h)
        if size and with_mips:
            mips = struct.unpack_from("<I", b, off + 12)[0] >> 28     # the header's count, not mip_count
            size = sum(level_size(typ, max(w >> i, 1), max(h >> i, 1)) for i in range(mips + 1))
        yield name, typ, w, h, (b[off + 16:off + 16 + size] if size else None), pal

# SHPX type -> Xbox D3D format, as the engine's switch creates them: 0x60 DXT1, 0x61 DXT3,
# 0x62 DXT5, 0x64 A8, 0x7B P8, 0x7D A8R8G8B8; header flag 0x2000 = swizzled (else linear)
def to_rgba(typ, w, h, px, pal, swizzled=True):
    """Decode 0x7B (8-bit paletted), 0x64 (A8 -> 0,0,0,a) and 0x7D (ARGB) to RGBA bytes. DXT stays compressed."""
    out = bytearray(w * h * 4)
    for y in range(h):
        for x in range(w):
            s = unswizzle_index(x, y, w, h) if swizzled else y * w + x
            if typ == 0x64:
                out[(y * w + x) * 4 + 3] = px[s]; continue
            c = pal[px[s] * 4:px[s] * 4 + 4] if typ == 0x7B else px[s * 4:s * 4 + 4]
            d = (y * w + x) * 4
            out[d:d + 4] = bytes((c[2], c[1], c[0], c[3]))   # BGRA -> RGBA
    return bytes(out)

# ---------------------------------------------------------------- compartments (.cpt + .rtc)
def compartment_objects(cpt, rtc):
    """A compartment's ELF objects are split: .cpt holds header + .data, .rtc holds the rest."""
    assert struct.unpack_from("<I", cpt, 0)[0] == 0x25 and rtc[:4] == b"RTC\0"
    tab, = struct.unpack_from("<I", cpt, 0x2C)
    n, = struct.unpack_from("<I", rtc, 0x10)          # .rtc: magic, hash, version 2, size, object count
    out = []
    for i in range(n):
        co, cs = struct.unpack_from("<2I", cpt, tab + 4 + i * 8)
        _, ro, rl = struct.unpack_from("<3I", rtc, 0x18 + i * 12)
        out.append(ElfObject(cpt[co:co + cs] + rtc[ro:ro + rl]))
    return out

def compartment_textures(cpt):
    """The texture pack is an SHPX file at 0x80, its size in the header at 0x0C."""
    size, = struct.unpack_from("<I", cpt, 0x0C)
    pack = cpt[0x80:0x80 + size]
    return pack if pack[:4] == b"SHPX" else b""     # some compartments carry no textures

def pack_names(pack):
    return {nm for nm, *_ in shpx_images(pack)} if pack else set()

def is_packed_unit(ws):
    for w in ws:
        sx = lambda v, n: v - (1 << n) if v >> (n - 1) else v
        x, y, z = sx(w & 0x7FF, 11) / 1023, sx((w >> 11) & 0x7FF, 11) / 1023, sx(w >> 22, 10) / 511
        if not 0.97 < (x * x + y * y + z * z) ** 0.5 < 1.03 and (x, y, z) != (0, 0, 0): return False   # zero = filler vertex
    return True

class CompMesh:
    pass

# Per-mesh shader parameters. A compartment render method's parameter table starts at RM+0x40 with
# 8-byte entries {u32, pointer}; entry k feeds command k of the parent render method's constant-upload
# list (eaglrm.o). Per family: pixel constants 0..3, family vertex constants (Envmap: mode; Falloff: clamp,
# offset/scale, colour facing, colour edge-on), and which constant's .a is the fog strength
# (-1 = Texture1 form: colour CFog::FogColor x ps0.b, strength ps0.a).
RM_PARAMS = {
    "Texture1":         ((16, 17, None, None), (None,) * 4, -1),
    "Texture1Lightmap": ((20, 21, None, None), (None,) * 4, 1),
    "Texture1Envmap":   ((22, 23, None, None), (21, None, None, None), 1),
    "Texture2":         ((18, 19, 20, None), (None,) * 4, 2),
    "Texture2Lightmap": ((22, 23, 24, 25), (None,) * 4, 3),
    "Falloff_Texture1": ((20, 21, None, None), (11, 13, 14, 15), -1),
    "Falloff_Texture2": ((22, 23, 24, None), (13, 15, 16, 17), 2),
}

_FACTORS = {"ZERO": 0, "ONE": 1, "SRCCOLOR": 0x300, "INVSRCCOLOR": 0x301, "SRCALPHA": 0x302, "INVSRCALPHA": 0x303,
            "DESTALPHA": 0x304, "INVDESTALPHA": 0x305, "DESTCOLOR": 0x306, "INVDESTCOLOR": 0x307, "SRCALPHASAT": 0x308,
            "CONSTANTCOLOR": 0x8001, "INVCONSTANTCOLOR": 0x8002, "CONSTANTALPHA": 0x8003, "INVCONSTANTALPHA": 0x8004}
_ABM = {"OFF": (1, 0, 0x8006), "BLEND": (0x302, 0x303, 0x8006), "ADD": (0x302, 1, 0x8006),
        "ATTENUATE": (0x302, 0, 0x8006), "MODULATE": (0x306, 0, 0x8006), "SUBTRACT": (1, 1, 0x800B)}
_XBO = {"ADD": 0x8006, "MIN": 0x8007, "MAX": 0x8008, "SUBTRACT": 0x800A, "REVSUBTRACT": 0x800B}

def parse_state(s):
    """GeoPrimState string -> dict, with the engine's defaults for missing keys."""
    st = dict(blend=False, atest=True, aref=16, zwrite=True, cull=False, src=0x302, dst=0x303, eq=0x8006, colour=0)
    for kv in (s or "").strip(";").split(";"):
        k, _, v = kv.partition("=")
        if k == "SetTransparencyMethod": st["blend"] = v == "EAGL::TM_ALPHA"
        elif k == "SetAlphaBlendMode": st["src"], st["dst"], st["eq"] = _ABM[v[len("EAGL::ABM_"):]]
        elif k == "XBOXEXTOBJ_SetAlphaBlend":
            a, b, c = (x.split("_", 1)[1] for x in v.split(","))
            st["src"], st["dst"], st["eq"] = _FACTORS[a], _FACTORS[b], _XBO[c]
        elif k == "SetAlphaTestEnable": st["atest"] = v == "true"
        elif k == "SetAlphaCompareValue": st["aref"] = int(v)
        elif k == "XBOXEXTOBJ_SetZWritesEnable": st["zwrite"] = v == "true"
        elif k == "SetCullEnable": st["cull"] = v == "true"
        elif k == "XBOXEXTOBJ_SetBlendColour": st["colour"] = int(v, 16) & 0xFFFFFFFF   # engine: sscanf "0x%x"
    return st

def rm_param(o, rm, k):
    """(external symbol name, None) or (None, 4 floats) for parameter k of a render method; None if absent."""
    off = rm + 0x40 + 8 * k
    if off not in o.rels: return None
    nm, v = o.target(off)
    if nm is not None: return nm, None
    return None, struct.unpack_from("<4f", o.data, v)

# vertex-program registers per shader family (main variant): position scale S (origin = S + 1), uv scale U
VS_DEQUANT = {"Texture1": (-53, -51), "Texture1Lightmap": (-44, -42), "Texture1Envmap": (-44, -42),
              "Texture2": (-49, -47), "Texture2Lightmap": (-40, -36), "Falloff_Texture1": (-49, -47),
              "Falloff_Texture2": (-45, -43)}

def rm_commands(o, rm):
    """the render method's command list (RM+0): [(op, args)], words are op << 16 | length"""
    if rm not in o.rels: return []
    nm, p = o.target(rm)
    if nm is not None: return []
    out = []
    while len(out) < 128:
        w, = struct.unpack_from("<I", o.data, p)
        if w == 0: break
        op, n = w >> 16, w & 0xffff
        out.append((op, struct.unpack_from("<%di" % (n - 1), o.data, p + 4) if n > 1 else ()))
        p += 4 * max(n, 1)
    return out

def vs_const(o, rm, reg):
    """vec4 written to VS register reg by an op 5/6 command; command k's data pointer is at RM+0x40+8k"""
    for k, (op, a) in enumerate(rm_commands(o, rm)):
        if op in (5, 6) and len(a) > 1 and a[1] == reg:
            off = rm + 0x40 + 8 * k
            if off not in o.rels: return None
            nm, v = o.target(off)
            return None if nm else struct.unpack_from("<4f", o.data, v)
    return None

def parse_compartment(cpt, rtc):
    """Meshes: dequantised positions, uv0, optional lightmap uv1, colour, normal, strip indices, texture."""
    return parse_objects(compartment_objects(cpt, rtc))

# Placed-object (".msh") families: UV-scale register; position dequantisation comes from the model
# (__Model +0x4c scale, +0x5c origin, x 1/32767: the model draw -> command 38)
MSH_UV = {"Msh_Texture1": -71, "Msh_Texture1Envmap": -64}

def msh_object(msh, rtc):
    """A .msh file (header 0x12, ELF data part at 0x100, length at +0x14) completed by its entry in the level's
    symbols.rtc ({hash, offset, length} per object; the .msh header's word at +0x34 is the hash)."""
    h, = struct.unpack_from("<I", msh, 0x34)
    n, = struct.unpack_from("<I", rtc, 0x10)
    for i in range(n):
        hh, off, ln = struct.unpack_from("<3I", rtc, 0x18 + i * 12)
        if hh == h and h:
            el, hs = struct.unpack_from("<I", msh, 0x14)[0], struct.unpack_from("<I", msh, 0x10)[0]
            hs = hs if hs >= 0x100 else 0x100   # +0x10: the header size (0x280 for the meshes with +0x30 locators)
            return ElfObject(msh[hs:hs + el] + rtc[off:off + ln])
    return None

def model_quant(o):
    """(scale xyz, origin xyz) of the object's __Model, or None"""
    for name, val, typ, shn in o.syms:
        if name.startswith("__Model:::"):
            return struct.unpack_from("<3f", o.data, val + 0x4c), struct.unpack_from("<3f", o.data, val + 0x5c)
    return None

def parse_objects(objs):
    meshes = []
    for o in objs:
        vbs, rms = {}, {}
        for name, val, typ, shn in o.syms:
            m = re.match(r"__VB:::__GPvb_(\d+)_(\d+)_", name)
            if m: vbs.setdefault(int(m.group(2)), []).append((int(m.group(1)), val))
            m = re.match(r"__RM:::__GP_RM_.*_(\d+)$", name)
            if m: rms[int(m.group(1))] = val
        for k, rm in sorted(rms.items()):
            hdr = [struct.unpack_from("<5I", o.data, v) for _, v in sorted(vbs[k])]
            assert hdr[0][2] in (6, 12) and all(h[2] == 4 for h in hdr[1:]), "unexpected strides"
            quantised = hdr[0][2] == 6          # int16 x3 + origin/scale; 12 = float x3 (untextured meshes)
            n = hdr[0][1] // hdr[0][2]
            data = [o.data[h[4]:h[4] + h[1]] for h in hdr]
            # pointers in the render method; texture from the first SHAPENAME reference
            ptrs, tex, textures, family, gps, clamp = set(), None, [], None, None, []
            for off in range(rm, rm + 0x200, 4):
                if off in o.rels:
                    nm, v = o.target(off)
                    if nm is None: ptrs.add(v)
                    elif "SHAPENAME=" in nm:
                        t = re.search(r"SHAPENAME=([^,;]+)", nm).group(1)
                        if tex is None: tex = t
                        if len(textures) < 3:
                            textures.append(t)      # stage order; address mode from the binding (TAR)
                            clamp.append(("SetClampU=EAGL::XBOXCM_CLAMP" in nm) | ("SetClampV=EAGL::XBOXCM_CLAMP" in nm) << 1)
                    elif gps is None and "GeoPrimState" in nm:
                        gps = nm.split("UID=")[1].split(";", 1)[1] if "UID=" in nm else ""
                    elif family is None and nm.startswith("ParentRM_Moh3_Cpt_"):
                        family = nm[len("ParentRM_Moh3_Cpt_"):]
                    elif family is None and nm.startswith("ParentRM_Moh3_Msh_"):
                        family = "Msh_" + nm[len("ParentRM_Moh3_Msh_"):]
            # dequantisation exactly as the family's vertex program: pos = v * c[S].xyz + c[S+1].xyz,
            # uv = v * c[U].x; the constants come from this render method's own VS-constant commands
            uvscale = 1 / 1024
            msh = family.startswith("Msh_")
            if msh:
                uvc = vs_const(o, rm, MSH_UV[family]) if family in MSH_UV else None
                if uvc: uvscale = uvc[0]
                if quantised:
                    q = model_quant(o)
                    scale, origin = tuple(x / 32767 for x in q[0]), q[1]
            elif quantised:
                S, U = VS_DEQUANT[family]
                scale, origin, uvc = vs_const(o, rm, S), vs_const(o, rm, S + 1), vs_const(o, rm, U)
                assert scale and origin, "no position constants"
                if uvc: uvscale = uvc[0]
            # indices: a pointer to the count, and a pointer 0x20 after it to the u16 list
            idx = None
            for p in ptrs:
                if p + 0x20 in ptrs:
                    c, = struct.unpack_from("<I", o.data, p)
                    if 0 < c < 200000 and p + 0x20 + 2 * c <= len(o.data):
                        cand = struct.unpack_from("<%dH" % c, o.data, p + 0x20)
                        if max(cand) < n: idx = cand
            assert idx, "no index list"
            rest = data[1:]          # streams end with colour, normal; before them: [tangent] uv [lightmap uv] [uv]
            first_words = struct.unpack_from("<%dI" % n, rest[0])
            # a tangent stream only occurs with 4+ streams; with 3 the first is always UV (whose values
            # can happen to decode as unit vectors, e.g. UVs of exactly 0 and 1)
            # known families declare v0 position, then the UV sets, then colour and normal (op9 stream
            # commands); only an unknown family falls back to the tangent check
            if family in VS_DEQUANT or family == "Color" or msh: uvs = rest[:-2]
            else: uvs = rest[1:-2] if len(rest) > 3 and is_packed_unit(first_words) else rest[:-2]
            m = CompMesh()
            m.count = n; m.texture = tex; m.indices = idx
            m.textures = textures; m.family = family     # all texture references in order; shader family
            m.clamp = clamp + [0] * (3 - len(clamp))       # per stage: bit 0 clamp U, bit 1 clamp V
            if quantised:
                m.pos = [tuple(origin[a] + v[a] * scale[a] for a in range(3))
                         for v in (struct.unpack_from("<3h", data[0], i * 6) for i in range(n))]
            else:
                m.pos = [struct.unpack_from("<3f", data[0], i * 12) for i in range(n)]
            m.uv = [tuple(c * uvscale for c in struct.unpack_from("<2h", uvs[0], i * 4)) for i in range(n)] if uvs else None
            m.uv2 = [tuple(c * uvscale for c in struct.unpack_from("<2h", uvs[1], i * 4)) for i in range(n)] if len(uvs) > 1 else None
            m.color = rest[-2]; m.normal = rest[-1]
            m.uv3 = [tuple(c * uvscale for c in struct.unpack_from("<2h", uvs[2], i * 4)) for i in range(n)] if len(uvs) > 2 else None
            m.state = parse_state(gps)
            m.ps = [(0, 0, 1, 1)] * 4; m.vs = [(0, 0, 0, 0)] * 4; m.fog_c, m.fog_k = 1.0, 1.0
            if msh:
                # pixel constants straight from the command list (op34/35: c[index]); prop fog: colour = the
                # fog render state (level fog), strength = final-combiner constant .a (c0 Texture1, c1 Envmap)
                for k, (op, a) in enumerate(rm_commands(o, rm)):
                    if op in (34, 35) and len(a) > 1 and 0 <= a[1] < 4:
                        r = rm_param(o, rm, k)
                        if r and r[1]: m.ps[a[1]] = r[1]
                m.fog_c = 1.0
                m.fog_k = 0.0 if family == "Msh_Color" else m.ps[1 if family == "Msh_Texture1Envmap" else 0][3]
                if family == "Msh_Texture1Envmap":
                    pl, sc, k67, org = vs_const(o, rm, -63), vs_const(o, rm, -62), vs_const(o, rm, -67), vs_const(o, rm, -61)
                    m.vs[0] = (pl[0] if pl else 0.0, 0, 0, 0)        # planar flag (c[-63].x >= 0.5)
                    # the env vertex position the program uses: v0 * c[-62] * c[-67].x + c[-61] (object space)
                    raw = [struct.unpack_from("<3h", data[0], i * 6) for i in range(n)] if quantised else m.pos
                    m.envpos = [tuple(v[a] * sc[a] * k67[0] + org[a] for a in range(3)) for v in raw]
            elif family in RM_PARAMS:
                psk, vsk, fogi = RM_PARAMS[family]
                fogcol = False
                for j, k in enumerate(psk):
                    r = rm_param(o, rm, k) if k is not None else None
                    if r and r[1]: m.ps[j] = r[1]
                    elif r and j == 1 and "CFog::FogColor" in r[0]: fogcol = True
                for j, k in enumerate(vsk):
                    r = rm_param(o, rm, k) if k is not None else None
                    if r and r[1]: m.vs[j] = r[1]
                if fogi < 0:
                    if fogcol: m.fog_c, m.fog_k = m.ps[0][2], m.ps[0][3]
                else: m.fog_k = m.ps[fogi][3]
            meshes.append(m)
    return meshes

def check_comp(viv_path):
    b = open(viv_path, "rb").read()
    files = {n: b[o:o + s] for n, o, s in read_entries(b)}
    total = tris = verts = lm = lm01 = untex = unresolved = 0
    lo, hi = [1e9] * 3, [-1e9] * 3
    level_pack = set().union(*(pack_names(compartment_textures(files[n])) for n in files if n.endswith(".cpt")))
    for name in sorted(files):
        if not name.endswith(".cpt"): continue
        cpt, rtc = files[name], files[name[:-4] + ".rtc"]
        meshes = parse_compartment(cpt, rtc)
        for m in meshes:
            if m.texture is None: untex += 1
            elif m.texture not in level_pack: unresolved += 1     # textures may live in any compartment of the level
            if m.uv2 is not None and all(-0.01 <= c <= 1.01 for t in m.uv2 for c in t): lm01 += 1   # lightmap-like
            assert is_packed_unit(struct.unpack_from("<%dI" % m.count, m.normal)), f"{name}: bad normals"
            for p in m.pos:
                for a in range(3): lo[a] = min(lo[a], p[a]); hi[a] = max(hi[a], p[a])
            tris += sum(1 for i in range(len(m.indices) - 2) if len(set(m.indices[i:i + 3])) == 3)
            verts += m.count; lm += m.uv2 is not None
        total += len(meshes)
    print(f"compartments ok: {total} meshes ({lm} with a second UV set, {lm01} of them in 0..1, {untex} untextured, {unresolved} texture outside comp.viv), "
          f"{verts} vertices, {tris} triangles, "
          f"bounds ({lo[0]:.0f} {lo[1]:.0f} {lo[2]:.0f})-({hi[0]:.0f} {hi[1]:.0f} {hi[2]:.0f})")

# ---------------------------------------------------------------- checks
def check(viv_path):
    b = open(viv_path, "rb").read()
    files = {n: b[o:o + s] for n, o, s in read_entries(b)}
    shapes = {}
    for n, d in files.items():
        if n.lower().endswith((".xsh", ".csf")):
            for name, typ, w, h, px, pal in shpx_images(d):
                assert px is not None, f"{n}: unknown texture type {typ:#x}"
                assert typ != 0x7B or pal, f"{n}: paletted image without palette"
                shapes.setdefault(name, (n, typ, w, h))
    models = subs = verts = missing = 0
    for n, d in sorted(files.items()):
        if not (n.endswith(".mesh.o") and d[:4] == b"\x7fELF"): continue
        models += 1
        for sm in parse_model(d):
            subs += 1; verts += sm.count
            P = positions(sm); N = normals(sm)
            assert all(abs(c) < 1e4 for p in P for c in p), f"{n}: bad position"
            assert all(0.95 < (x*x + y*y + z*z) ** .5 < 1.05 or (x, y, z) == (0, 0, 0) for x, y, z in N), f"{n}: bad normal"
            if sm.texture and sm.texture not in shapes: missing += 1
    print(f"models {models}, submeshes {subs}, vertices {verts}, textures {len(shapes)}, "
          f"submeshes with unresolved texture {missing}")

if __name__ == "__main__":
    if sys.argv[1] == "check": check(sys.argv[2])
    elif sys.argv[1] == "check-comp": check_comp(sys.argv[2])
