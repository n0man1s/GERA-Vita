"""Compartment models survey: a compartment's model list (+0xe4) is the "Model" entry of
each object in the .cpt object table, in table order. The compartment node's render submits model 0 to
bucket 3 and models 1.. to bucket 9, keyed int(|model +0x8c - camera|^2). Lists, per level and compartment, each
model's +0x8c centre, +0x98 radius, and its render methods' families and blend (GeoPrimState).
usage: cptmodels.py [level ...]   (default: every campaign level; -v lists the models 1..)"""
import sys, os, glob, struct, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); import eagl
from viv import read_entries
G = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'GoldenEye Rogue Agent', 'DATA')   # your own dump, in the repository root
args = [a for a in sys.argv[1:] if not a.startswith('-')]; verbose = '-v' in sys.argv
tot = collections.Counter(); fams = collections.Counter()
for vp in sorted(glob.glob(G + '/1/*/comp.viv')):
    lv = vp.split('/')[-2]
    if args and lv not in args: continue
    b = open(vp, 'rb').read(); files = {n: b[o:o + s] for n, o, s in read_entries(b)}
    for n in sorted(files):
        if not n.endswith('.cpt') or n[:-4] + '.rtc' not in files: continue
        cpt = files[n]
        tab, = struct.unpack_from('<I', cpt, 0x2c); cnt, = struct.unpack_from('<I', cpt, tab)
        empty = sum(1 for i in range(cnt) if struct.unpack_from('<I', cpt, tab + 8 + i * 8)[0] == 0)
        objs = eagl.compartment_objects(cpt, files[n[:-4] + '.rtc'])
        tot['cpt'] += 1; tot['models'] += len(objs); tot['empty table entries'] += empty
        if cnt != len(objs): tot['count mismatch'] += 1
        for mi, o in enumerate(objs):
            mdl = [s for s in o.syms if s[0].startswith('__Model:::')]
            if not mdl: tot['no model'] += 1; continue
            mv = mdl[0][1]; c = struct.unpack_from('<3f', o.data, mv + 0x8c); r, = struct.unpack_from('<f', o.data, mv + 0x98)
            rms = []
            for s in o.syms:
                if not s[0].startswith('__RM:::') or (s[2] == 0 and s[3] == 0): continue
                fam = gps = None
                for off in range(s[1], s[1] + 0x200, 4):
                    if off in o.rels:
                        nm, v = o.target(off)
                        if nm and nm.startswith('ParentRM_') and not fam: fam = nm[len('ParentRM_Moh3_Cpt_'):]
                        if nm and 'GeoPrimState' in nm and not gps: gps = nm.split(';', 1)[1]
                if fam: rms.append((fam, eagl.parse_state(gps)))
            nb = sum(1 for f, st in rms if st['blend']); nz = sum(1 for f, st in rms if not st['zwrite'])
            if mi == 0:
                tot['model0 RMs'] += len(rms); tot['model0 blended'] += nb
            else:
                tot['models1+ RMs'] += len(rms); tot['models1+ blended'] += nb; tot['models1+ no zwrite'] += nz
                for f, st in rms: fams[(f, 'blend' if st['blend'] else 'opaque', 'z' if st['zwrite'] else 'noz')] += 1
            if verbose and mi:
                print(lv, n, 'model', mi, mdl[0][0][10:], 'c=(%.2f %.2f %.2f) r=%.2f' % (*c, r), len(rms), 'RMs,',
                      nb, 'blended', sorted(set(f for f, st in rms)))
    if verbose: print()
for k, v in tot.items(): print(k, v)
print('models 1.. by family / blend / z writes:')
for k, v in sorted(fams.items(), key=lambda x: -x[1]): print(' ', v, k)
