"""Placed objects of a level, resolved the way the engine does:
.bpd instance -> ChildType (directly a .crp path, or a *Def instance whose ChildType is) -> crp base name ->
levelfile.lfc object whose ObjectType == CRC32(base name) -> STATICOBJECT {Mesh} or SKELETALCOMPOSITEOBJECT
{Skeleton, MeshParts, MeshPartsBones}. Meshes are .msh files from level.viv completed by symbols.rtc.
World transform (row vectors): part vertex (bone-local) x bone world x instance (rot rows, pos). The bone world is
the forward kinematics of the pose (rest pose = the skeleton's default channels); the .skel.o
matrices are the inverse bind matrices (rest world x inverse bind = identity)."""
import struct, zlib
import numpy as np
import eagl, anim, bpd as bpdmod, lfc as lfcmod

def skeleton(b):
    """.skel.o (see anim.Skeleton): u32 @+0x10 bone count, then that many record offsets; record = 4x4 inverse bind matrix (row
    vectors, translation in row 3), then {name offset, name length, hash, parent index}"""
    n, = struct.unpack_from("<I", b, 0x10)
    bones = []
    for i in range(n):
        off, = struct.unpack_from("<I", b, 0x14 + 4 * i)
        M = np.array(struct.unpack_from("<16f", b, off), np.float64).reshape(4, 4)
        no, nl, h, par = struct.unpack_from("<IIIi", b, off + 0x40)
        bones.append((b[no:no + nl].decode("latin-1").rstrip("\0"), M, par))
    return bones

def lfc_strings(d, v, cnt):
    out, p = [], v
    for k in range(cnt):
        e = d.find(b"\0", p); out.append(d[p:e].decode("latin-1")); p = (e + 4) & ~3
    return out

def library(lfc):
    """ObjectType -> (class name, {attribute: value or [strings]})"""
    N = lfcmod.names(); lib = {}
    for ch, recs in lfcmod.load(lfc):
        attrs = {}
        for ah, t, cnt, v, ro in recs:
            name = N.get(ah, hex(ah))
            if t in (0, 4) and 0 < v < len(lfc): attrs[name] = lfc_strings(lfc, v, cnt) if cnt > 1 else lfc_strings(lfc, v, 1)[0]
            else: attrs[name] = v
        if "ObjectType" in attrs: lib[attrs["ObjectType"]] = (N.get(ch, hex(ch)), attrs)
    return lib

def instances(bpd_bytes, lfc, files, with_attrs=False):
    """[(instance name, class, lfc class, [(mesh file, 4x4 world matrix)])] for every placed object with art
    (with_attrs: a fifth element, the lfc object's attributes)"""
    B = bpdmod.Bpd(bpd_bytes); lib = library(lfc)
    NB = {zlib.crc32(s.encode()): s for s in B.strs}; NB.update(lfcmod.names())
    byname = {o["name"]: o for o in B.objs}
    def crp(o, depth=0):
        f = bpdmod.fields(B, o, NB).get("ChildType")
        if not f or not (0 < f[1] < len(B.strs)): return None
        s = B.strs[f[1]]
        if s.lower().endswith(".crp"): return s
        return crp(byname[s], depth + 1) if s in byname and depth < 3 else None
    out = []
    for o in B.objs:
        if o["cls"].endswith("Def"): continue
        c = crp(o)
        if not c: continue
        base = c.replace("\\", "/").split("/")[-1][:-4]
        ent = lib.get(zlib.crc32(base.encode()))
        if not ent or ent[0] not in ("STATICOBJECT", "SKELETALCOMPOSITEOBJECT"): continue
        r = o["rot"]
        W = np.eye(4); W[0, :3] = r[0:3]; W[1, :3] = r[3:6]; W[2, :3] = r[6:9]; W[3, :3] = o["pos"]
        cls, a = ent; parts = []
        if cls == "STATICOBJECT":
            parts.append((a["Mesh"], W))
        else:
            S = anim.Skeleton(files[a["Skeleton"]]); R = S.fk(S.rest_pose())
            bones = {j["name"]: np.array(R[i]) for i, j in enumerate(S.joints)}
            mp, mb = a["MeshParts"], a["MeshPartsBones"]
            mp, mb = ([mp], [mb]) if isinstance(mp, str) else (mp, mb)
            for m, bn in zip(mp, mb): parts.append((m, bones[bn] @ W))
        out.append((o["name"], o["cls"], cls, parts, a) if with_attrs else (o["name"], o["cls"], cls, parts))
    return out

def world_meshes(level_files, rtc, bpd_bytes, lfc):
    """Parsed meshes of all placed objects, transformed to world space: positions and the env-map position by
    the full matrix; normals left in object space (the prop env-map program uses them untransformed)."""
    cache, out = {}, []
    for name, cls, lcls, parts in instances(bpd_bytes, lfc, level_files):
        for mesh, M in parts:
            if mesh not in cache:
                o = eagl.msh_object(level_files[mesh], rtc) if mesh in level_files else None
                cache[mesh] = eagl.parse_objects([o]) if o else []
            for m in cache[mesh]:
                w = eagl.CompMesh(); w.__dict__.update(m.__dict__)
                P = np.c_[np.array(m.pos), np.ones(m.count)] @ M
                w.pos = [tuple(p) for p in P[:, :3]]
                if getattr(m, "envpos", None): w.envpos = [tuple(p) for p in (np.c_[np.array(m.envpos), np.ones(m.count)] @ M)[:, :3]]
                w.instance = name; w.part = mesh
                out.append(w)
    return out
