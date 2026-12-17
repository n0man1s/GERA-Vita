#!/usr/bin/env python3
"""Compartment / placed-mesh method bindings: eagl_cpt.c's RM+0x200 relocation scan (emulated) vs the method's own
command list (op15 (flags, stage) binds its TAR to that stage; op16 GeoPrimState; op14 index
buffer, op2 count; family = RM+0x1c). One line per difference, then a summary.
  cptbindcheck.py <level dir>"""
import os, re, struct, sys
sys.path.insert(0, os.path.dirname(__file__))
from viv import read_entries
from eagl import compartment_objects, msh_object, rm_commands

def ext(o, off):
    if off not in o.rels: return None
    s = o.syms[o.rels[off]]
    return None if s[2] == 3 or s[3] == o_data_index(o) else s[0]

def o_data_index(o):
    return getattr(o, "_di", None)

def shape(nm):
    m = re.search(r"SHAPENAME=([^,;]+)", nm or "")
    return m.group(1)[:7] if m else None

def scan(o, rm, n):
    """eagl_cpt.c parse_object's scan, emulated"""
    texs, gps, fam, idx = [], None, None, None
    for off in range(rm, min(rm + 0x200, len(o.data) - 3), 4):
        if off not in o.rels: continue
        s = o.syms[o.rels[off]]
        if s[2] != 3:   # external (the C also excludes .data-defined; none are named TARs)
            nm = s[0]
            if "SHAPENAME=" in nm:
                if len(texs) < 3: texs.append(nm)
                elif not texs: texs.append(nm)
            elif gps is None and "GeoPrimState" in nm: gps = nm
            elif fam is None and (nm.startswith("ParentRM_Moh3_Cpt_") or nm.startswith("ParentRM_Moh3_Msh_")): fam = nm
            continue
        t = o.u32(off)
        if t + 0x24 > len(o.data) or idx is not None: continue
        cnt = o.u32(t); lst = t + 0x20
        if cnt == 0 or cnt > 200000 or lst + 2 * cnt > len(o.data): continue
        if not any(o.u32(o2) == lst and o2 in o.rels for o2 in range(rm, min(rm + 0x200, len(o.data) - 3), 4)): continue
        if max(struct.unpack_from("<%dH" % cnt, o.data, lst)) < n: idx = (lst, cnt)
    return texs, gps, fam, idx

def walk(o, rm):
    st, gps, ib, cnt = {}, None, None, None
    for c, (op, a) in enumerate(rm_commands(o, rm)):
        off = rm + 0x40 + 8 * c
        if off not in o.rels: continue
        s = o.syms[o.rels[off]]; local = s[2] == 3
        if op == 15 and len(a) >= 2 and not local: st[a[1]] = s[0]
        elif op == 16 and not local: gps = s[0]
        elif op == 14 and local: ib = o.u32(off)
        elif op == 2 and local: cnt = o.u32(o.u32(off))
    fam = None
    if rm + 0x1c in o.rels:
        s = o.syms[o.rels[rm + 0x1c]]
        if s[2] != 3: fam = s[0]
    return st, gps, fam, (ib, cnt) if ib is not None and cnt else None

def objects(d):
    b = open(os.path.join(d, "comp.viv"), "rb").read() if os.path.exists(os.path.join(d, "comp.viv")) else b""
    if b:
        f = {n: b[o:o + s] for n, o, s in read_entries(b)}
        for n in sorted(f):
            if n.endswith(".cpt") and n[:-4] + ".rtc" in f:
                for i, ob in enumerate(compartment_objects(f[n], f[n[:-4] + ".rtc"])): yield "%s#%d" % (n, i), ob
    lv = open(os.path.join(d, "level.viv"), "rb").read()
    f = {n: lv[o:o + s] for n, o, s in read_entries(lv)}
    rtc = open(os.path.join(d, "symbols.rtc"), "rb").read()
    for n in sorted(f):
        if n.endswith(".msh"):
            ob = msh_object(f[n], rtc)
            if ob: yield n, ob

def main():
    d = sys.argv[1]; lvl = os.path.basename(d.rstrip("/"))
    tot = dict(methods=0, base=0, stage=0, ntex=0, clamp=0, gps=0, fam=0, idx=0, nobase=0, noop15=0, stage_nontar=0)
    for name, o in objects(d):
        vbs = {}
        for nm, val, *_ in o.syms:
            m = re.match(r"__VB:::__GPvb_(\d+)_(\d+)_", nm)
            if m: vbs.setdefault(int(m.group(2)), []).append(val)
        rms = {}
        for nm, val, *_ in o.syms:
            if nm.startswith("__RM:::"): rms[int(nm.rsplit("_", 1)[1])] = val
        for k in sorted(rms):
            if len(vbs.get(k, [])) < 3: continue
            hdr = min(vbs[k]); size, stride = struct.unpack_from("<2I", o.data, hdr + 4)
            # position stream = the lowest-numbered VB
            first = sorted((int(re.match(r"__VB:::__GPvb_(\d+)_", nm).group(1)), v) for nm, v, *_ in o.syms
                           if re.match(r"__VB:::__GPvb_\d+_%d_" % k, nm))[0][1]
            size, stride = struct.unpack_from("<2I", o.data, first + 4)
            n = size // stride if stride in (6, 12) else 0
            rm = rms[k]; tot["methods"] += 1
            texs, gps, fam, idx = scan(o, rm, n)
            st, wg, wf, wi = walk(o, rm)
            where = "%s %s rm %d" % (lvl, name, k)
            stages = [st.get(i) for i in range(3)]
            if not st: tot["noop15"] += 1; print(where, "no op15")
            if 0 not in st or not shape(st.get(0)): tot["nobase"] += 1; print(where, "stage0 not a named TAR:", st.get(0))
            base_c = shape(texs[0]) if texs else None
            if base_c != shape(st.get(0)): tot["base"] += 1; print(where, "BASE scan %s op15 %s" % (base_c, shape(st.get(0))))
            for i in range(3):
                c = texs[i] if i < len(texs) else None
                w = stages[i] if stages[i] and "SHAPENAME=" in stages[i] else None
                if stages[i] and "SHAPENAME=" not in stages[i]: tot["stage_nontar"] += 1
                if shape(c) != shape(w):
                    tot["stage"] += 1; print(where, "STAGE %d scan %s op15 %s (op15 raw %s)" % (i, shape(c), shape(w), (stages[i] or "")[:50]))
                elif c and w and c != w: tot["clamp"] += 1; print(where, "STAGE %d same shape, different TAR: %s | %s" % (i, c[:90], w[:90]))
            nw = sum(1 for i in st if i < 3 and "SHAPENAME=" in (st[i] or ""))
            if len(texs) != nw: tot["ntex"] += 1; print(where, "NTEX scan %d op15 %d %s" % (len(texs), nw, sorted(st)))
            if gps != wg: tot["gps"] += 1; print(where, "GPS scan %s | op16 %s" % ((gps or "")[:70], (wg or "")[:70]))
            if (fam or "") != (wf or "") and wf and (wf.startswith("ParentRM_Moh3_Cpt_") or wf.startswith("ParentRM_Moh3_Msh_")):
                tot["fam"] += 1; print(where, "FAM scan %s | RM+0x1c %s" % (fam, wf))
            if idx != wi: tot["idx"] += 1; print(where, "IDX scan %s | op14/op2 %s" % (idx, wi))
    print("SUMMARY", lvl, " ".join("%s=%d" % kv for kv in tot.items()))

if __name__ == "__main__":
    main()
