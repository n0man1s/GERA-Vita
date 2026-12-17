#!/usr/bin/env python3
"""Summarise every file type in the user's game data, including files inside .viv archives."""
import collections, os, sys
sys.path.insert(0, os.path.dirname(__file__))
from viv import read_entries

def main(root):
    stats = collections.defaultdict(lambda: [0, 0, collections.Counter()])
    def add(name, data_head, size):
        ext = os.path.splitext(name)[1].lower() or "(none)"
        s = stats[ext]; s[0] += 1; s[1] += size; s[2][data_head[:4].hex()] += 1
    for dp, _, fs in os.walk(root):
        for f in fs:
            p = os.path.join(dp, f)
            if f.lower().endswith(".viv"):
                b = open(p, "rb").read()
                for name, off, size in read_entries(b):
                    add(name, b[off:off + 4], size)
            else:
                with open(p, "rb") as fh:
                    add(f, fh.read(4), os.path.getsize(p))
    print(f"{'ext':8} {'files':>6} {'MB':>8}  common magic")
    for ext, (n, sz, mg) in sorted(stats.items(), key=lambda kv: -kv[1][1]):
        top = ", ".join(f"{m}x{c}" for m, c in mg.most_common(2))
        print(f"{ext:8} {n:6} {sz / 1e6:8.1f}  {top}")

if __name__ == "__main__":
    main(sys.argv[1])
