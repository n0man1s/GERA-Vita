"""Compartment visibility tree (cpt header +0x4c; traced /): nodes {+4 type
(1 = leaf), +8 flags, +0xc OBB (half extents, 3 axes, centre), +0x48 / +0x4c children}; a leaf's +0x48 -> {model
count, per model -> {n, n x {group, ?, flags, 0, 0}}}. Survey of the leaf flags (bit 2 = may take dynamic lights)."""
import sys, os, struct, collections; sys.path.insert(0, os.path.dirname(__file__)); import viv
ROOT = sys.argv[1]
tot = collections.Counter(); lit = collections.Counter()
for lv in sorted(os.listdir(os.path.join(ROOT, 'DATA/1'))):
    p = os.path.join(ROOT, 'DATA/1', lv, 'comp.viv')
    if not os.path.exists(p): continue
    b = open(p, 'rb').read(); F = {n: (o, s) for n, o, s in viv.read_entries(b)}
    for n in sorted(F):
        if not n.endswith('.cpt'): continue
        o0, s0 = F[n]; c = b[o0:o0 + s0]
        u = lambda o: struct.unpack_from('<I', c, o)[0]
        root = u(0x4c)
        if not root: tot[(lv, 'notree')] += 1; continue
        st = [root]; groups = set(); lg = set()
        while st:
            o = st.pop()
            if u(o + 4) == 1:
                L = u(o + 0x48); nm = u(L)
                for m in range(nm):
                    q = u(L + 4 + 4 * m)
                    if not q: continue
                    for i in range(u(q)):
                        g, x, fl, a, bb = struct.unpack_from('<5I', c, q + 4 + 20 * i)
                        tot[fl] += 1
                        if fl & 2: lg.add((m, g))
                        groups.add((m, g))
            else:
                for k in (0x48, 0x4c):
                    if u(o + k): st.append(u(o + k))
        if lg: lit[lv] += len(lg); print(lv, n, 'groups', len(groups), 'light-receiving', len(lg))
print('flag values', dict(tot)); print('levels with light-receiving groups', dict(lit))
