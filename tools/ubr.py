"""EA sound alias table (audio.ubr, "UBER" v2) and mix buses (audio.bus, "UBUS"): a field table
{name CRC, type, offset} then fixed-size records. Field meanings after the instance
setup, the variation choice and the 3D volume.
usage: ubr.py <audio.ubr> [alias CRC hex ...]   |   ubr.py <audio.bus> bus"""
import struct, sys

FIELD = {0xeec5bfe7: "curve", 0xc016bada: "group", 0xa9b0ac1e: "weight", 0x32b69800: "chance",
         0xceb353d1: "vol_min", 0xf2be6c88: "vol_max", 0x55c19453: "nbanks", 0xff3a7b97: "stream_chan",
         0xf33d5c14: "positional", 0x9f89304e: "update3d", 0x016db2d0: "owner_stop", 0xa8f3f5e7: "Subtitle",
         0x6c8bdc62: "f6c8b", 0xa2bf7614: "pitch_min", 0x9eb2494d: "pitch_max", 0xe3c7a1d0: "min_dist",
         0xc60922ed: "max_dist", 0x4045bdb6: "delay_a", 0x7c4882ef: "delay", 0xbc1069ff: "index",
         0x7fff5f24: "banks", 0x20ad4490: "alias", 0xc6d01e9f: "bus", 0xb1d72e09: "fb1d7",
         0x986307c7: "f9863", 0x23d36127: "stream"}
SIZE = {0: 1, 1: 1, 2: 2, 3: 2, 4: 4, 5: 4, 6: 4, 7: 4, 8: 4, 9: 4}
FMT = {0: "b", 1: "B", 2: "h", 3: "h", 4: "I", 5: "i", 6: "f", 7: "I", 8: "I", 9: "I"}


class Table:
    def __init__(self, d):
        assert d[:4] in (b"UBER", b"UBUS")
        self.d = d
        ver, flag, nf, nr, rs = struct.unpack_from("<IIIII", d, 8)[0:5]
        self.nf, self.nr, self.rs = struct.unpack_from("<III", d, 0x10)
        self.fields = [struct.unpack_from("<III", d, 0x20 + 12 * i) for i in range(self.nf)]
        self.base = 0x20 + 12 * self.nf
        self.key = [o for h, t, o in self.fields if t == 7][0]

    def rec(self, i):
        a = self.base + i * self.rs
        r = {}
        for h, t, o in self.fields:
            r[FIELD.get(h, "%08x" % h)] = struct.unpack_from("<" + FMT[t], self.d, a + o)[0]
        return r

    def find(self, alias):
        return [self.rec(i) for i in range(self.nr)
                if struct.unpack_from("<I", self.d, self.base + i * self.rs + self.key)[0] == alias]


if __name__ == "__main__":
    t = Table(open(sys.argv[1], "rb").read())
    if len(sys.argv) > 2 and sys.argv[2] == "bus":
        for i in range(t.nr): print(t.rec(i))
    elif len(sys.argv) > 2:
        for a in sys.argv[2:]:
            for r in t.find(int(a, 16)): print(a, r)
    else:
        print(t.nf, "fields", t.nr, "records of", t.rs, "bytes")
        for h, ty, o in t.fields: print("  %08x %-10s type %d off %d" % (h, FIELD.get(h, "?"), ty, o))
