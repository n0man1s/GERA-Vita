"""EAGL compartment collision (.cdb) reader. Layout per the engine loader."""
import struct, glob, numpy as np, sys, os, collections
def sections(d):
    h = struct.unpack_from('<8I', d, 0)
    nv, vo, ns, so = h[2], h[3], h[6], h[7]
    V = np.frombuffer(d[vo:vo + 12 * nv], np.float32).reshape(nv, 3).astype(np.float64)
    out = []
    for i in range(ns):
        typ, nt, to, ao, bs, bo = struct.unpack_from('<6I', d, so + 24 * i)
        T = np.frombuffer(d[to:to + 8 * nt], np.uint16).reshape(nt, 4)
        A = np.frombuffer(d[ao:ao + 4 * nt], np.uint8).reshape(nt, 4)
        out.append((typ, T, A, bs, bo))
    return V, out
