#!/usr/bin/env python3
"""A synthetic walk-test trace for a level ("st" lines as GERA_WALK_TEST logs them): the player stands in every
script volume in .bpd order for a while (pressing use once), then away from everything; for script.py and
tools/scripthost to replay on any level.   tour.py <level dir> [frames per stop] > trace.txt"""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import script as S

def main():
    L = S.Level(sys.argv[1]); per = int(sys.argv[2]) if len(sys.argv) > 2 else 40
    dt = 2 / 59.94
    f = 0
    out = []
    def st(p, use=0):
        nonlocal f
        out.append("st %d %d %.5f %.5f %.5f %.6f %d" % (f, 1 if p else 0, *(p or (0, 0, 0)), dt, use)); f += 2
    for _ in range(10): st(None)
    far = (1e5, 1e5, 1e5)
    for o in L.B.objs:
        v = S.volume(L, o)
        if not v: continue
        p = list(o["pos"])
        if v[0] == 1: p[2] += (v[2] + v[3]) / 2
        for k in range(per): st(tuple(p), 1 if k == per // 4 else 0)
        for k in range(per // 2): st(far)
    for _ in range(300): st(far)                                   # long waits run out
    print("\n".join(out))

if __name__ == "__main__":
    main()
