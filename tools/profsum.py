#!/usr/bin/env python3
# profsum.py prof.log [section-substring ...]: per window fps, ms/frame, soldiers, quads and the named sections' ms
import re, sys
keys = sys.argv[2:] or ['shadows', 'present', 'skin: body', 'draw: compartments']
for l in open(sys.argv[1]):
    m = re.match(r'f(\d+) .*?([\d.]+) fps \(([\d.]+) ms/frame\).*?(\d+) systems (\d+) quads, (\d+) soldiers', l)
    if not m: continue
    secs = dict((k.strip(), float(v)) for k, v in re.findall(r'(?:\||;)\s*([^;|]+?) ([\d.]+)(?=;|$)', l.rstrip()))
    sel = ' '.join('%s=%.2f' % (k[:22], sum(v for s, v in secs.items() if k in s)) for k in keys)
    print('f%-6s %5s fps %6s ms  sol %-2s q %-4s | %s' % (m.group(1), m.group(2), m.group(3), m.group(6), m.group(5), sel))
