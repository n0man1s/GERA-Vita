"""Survey of the timed events in AnimationOperations (.aso, node +0x2c count, records from +0x2e:
{u16 frame (1/30 s), u16 type, u32 value, 4 bytes}) across levels. Usage: asoevents.py <level dirs...>"""
import sys, struct
sys.path.insert(0, "tools")
import viv, anim
from collections import Counter, defaultdict
types = Counter(); per = defaultdict(set); files = defaultdict(set)
for L in sys.argv[1:]:
    try: b = open(L + "/level.viv", "rb").read()
    except OSError: continue
    for n, o, s in viv.read_entries(b):
        if not n.lower().endswith(".aso"): continue
        d = b[o:o + s]
        for a in range(0, len(d) - 0x3a, 4):
            if anim.ASO_TAG.get(struct.unpack_from("<I", d, a)[0]) != "AnimationOperation": continue
            ne = struct.unpack_from("<H", d, a + 0x2c)[0]
            for i in range(ne):
                r = a + 0x2e + 12 * i
                if r + 12 > len(d): break
                fr, ty, val = struct.unpack_from("<HHI", d, r)
                types[ty] += 1; per[ty].add(val); files[ty].add(n)
for ty, c in types.most_common():
    print("type 0x%04x: %d events, %d values, files e.g. %s" % (ty, c, len(per[ty]), sorted(files[ty])[:6]))
