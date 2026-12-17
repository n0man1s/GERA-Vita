"""EA PathFinder 5 music map (mus_ctrl.mpf, "PFDx" v5) reader, after the executable's loader
and the accessors (nodes), (events), (globals), (remaps),
(sub-banks), (segments).
usage: mpf.py <mus_ctrl.mpf> [nodes|events|survey]"""
import struct, sys, collections

ACTION = {1: "IF", 2: "WAIT_MS", 3: "WAIT_BEAT", 4: "BRANCHTO", 5: "FADE_VOLUME", 6: "FADE_VAR8", 7: "FADE_PAN",
          8: "SET", 9: "EVENT", 0xd: "CALLBACK", 0xe: "MATH", 0xf: "PAUSE", 0x10: "LOAD_SUBBANK"}
NODE = {0: "SECTION", -1: "REPEAT", -2: "RANDOM", -3: "EVENT"}


class Mpf:
    def __init__(self, d):
        self.d = d
        assert d[:4] == b"xDFP" and d[4] == 5, "not a PathFinder 5 map"
        self.bank = d[0xc]; self.nsub = d[0xd]; self.nevents = d[0xf]
        self.nnodes = struct.unpack_from("<H", d, 0x12)[0]
        self.off = struct.unpack_from("<9I", d, 0x14)
        o = self.off
        self.node_index = struct.unpack_from("<%dh" % (self.nnodes + 1), d, o[0])
        self.event_index = struct.unpack_from("<%dh" % self.nevents, d, o[2])
        self.nseg = (len(d) - o[8]) // 8
        self.segments = [struct.unpack_from("<II", d, o[8] + 8 * i) for i in range(self.nseg)]

    def u32(self, a): return struct.unpack_from("<I", self.d, a)[0]

    def node(self, i):
        if i < 0 or i > self.nnodes: return None
        a = self.node_index[i] * 4
        w0, w1, w2, w3 = struct.unpack_from("<4I", self.d, a)
        n = dict(index=i, addr=a, kind=struct.unpack_from("<h", self.d, a)[0],
                 slot=w0 >> 16 & 0x1f, section=w0 >> 21 & 0x3f, repeat=w0 >> 27,
                 remap=self.d[a + 4], nbranch=w1 >> 12 & 0x1f, randint=(w1 & 0xe0000) == 0x20000,
                 beats=w1 >> 20 & 0xf, flags6=self.d[a + 6], bars=self.d[a + 7], parent=w2 & 0xffff,
                 w2=w2, w3=w3, event=w3 & 0xffffff)
        n["branches"] = [struct.unpack_from("<bbh", self.d, a + 0x10 + 4 * k) for k in range(n["nbranch"])]
        if n["kind"] > 0:
            n["seg_off"], n["seg_ms"] = self.segments[n["kind"] - 1]
        return n

    def event(self, k):
        a = self.event_index[k] * 4
        hdr = struct.unpack_from("<5I", self.d, a)
        n = self.d[a + 0xf]
        acts = []
        for j in range(n):
            a0, a1, a2 = struct.unpack_from("<3I", self.d, a + 0x14 + 12 * j)
            acts.append(dict(a0=a0, a1=a1, a2=a2, type=a1 >> 8 & 0x7f, t0=a1 >> 16 & 3, t1=a1 >> 18 & 3,
                             cls=a1 >> 20 & 7, op=a1 >> 23 & 7, lvl=a1 >> 26 & 7))
        return dict(index=k, addr=a, id=hdr[3] & 0xffffff, flags=hdr[4], nact=n, actions=acts, hdr=hdr)


if __name__ == "__main__":
    m = Mpf(open(sys.argv[1], "rb").read())
    what = sys.argv[2] if len(sys.argv) > 2 else "survey"
    if what == "nodes":
        for i in range(m.nnodes):
            n = m.node(i)
            k = n["kind"]
            print(i, NODE.get(k, "seg%d %dms" % (k, n.get("seg_ms", 0)) if k > 0 else k), "slot", n["slot"], "sec", n["section"],
                  "rep", n["repeat"], "beats", n["beats"], "bars", n["bars"], "f6 %02x" % n["flags6"], "parent", n["parent"],
                  "w3 %08x" % n["w3"], "br", n["branches"])
    elif what == "events":
        for k in range(m.nevents):
            e = m.event(k)
            print("event %d id 0x%06x flags %08x n %d" % (k, e["id"], e["flags"], e["nact"]), [hex(x) for x in e["hdr"]])
            for a in e["actions"]:
                print("   %-12s t0 %d t1 %d cls %d op %d lvl %d a0 %08x a1 %08x a2 %08x" % (
                    ACTION.get(a["type"], a["type"]), a["t0"], a["t1"], a["cls"], a["op"], a["lvl"], a["a0"], a["a1"], a["a2"]))
    else:
        kinds = collections.Counter(); acts = collections.Counter()
        for i in range(m.nnodes):
            n = m.node(i); kinds[NODE.get(n["kind"], "seg") if n["kind"] <= 0 else "seg"] += 1
        for k in range(m.nevents):
            for a in m.event(k)["actions"]: acts[(ACTION.get(a["type"], a["type"]), a["t0"], a["t1"])] += 1
        print("bank", m.bank, "sub", m.nsub, "nodes", m.nnodes + 1, "events", m.nevents, "segments", m.nseg)
        print(dict(kinds)); print(dict(acts))
