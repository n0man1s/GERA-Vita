"""GEARS rule scripts (.grs in level.viv), the AI scripting of an Encounter (its GEARBox field). Layout per the
engine's reader (header, objects, writers).

  'RAEG', u16 major (1), u16 minor (0), u32 object count, then objects:
    u32 class-name length (padded to 4, at least one NUL), u32 field count, class name,
    fields {u32 type, u32 CRC-32 of the field name, u32 size, data padded to 4}:
      0 string, 1 bool, 2 int, 3 float, 4 vector (16 bytes), 5 blob.
  The first object is GearboxInfo (version, NextUniqueID, Name, editor data). Objects refer to each other by
  ObjectName. An argument property P is an expression of PNumChunks chunks P<k>IsLiteral / P<k>Value:
  a non-literal chunk names a CDataSource class that takes the following chunks as its argument; the last chunk
  is a literal.

  gear.py <level dir> <file.grs>   dumps a file with field names resolved"""
import struct, zlib, sys, os

crc = lambda s: zlib.crc32(s.encode("latin-1"))

def _names():
    base = ["ObjectName", "Operator", "NumPredicates", "NumActions", "NumOperands", "DisableOnFire", "DisableOnlyForExecutor",
            "GEARS Core Major Version", "GEARS Core Minor Version", "NextUniqueID", "Name", "EditorOpaqueData"]
    props = ["SquadName", "EncounterName", "TriggerName", "PlayerNum", "NumGuysInSquad", "PercentageLeft", "HealthPercentage",
             "ShieldPercentage", "TimerName", "TestTime", "TimeoutTime", "MessageToPost", "MessageID", "MessageGroup", "MessageText",
             "Source", "Dest", "Arg0", "Arg1", "Min", "Max", "RuleName", "Enable", "ExecutorOnly", "GearBoxName", "SoundName",
             "WeaponName", "DummyArg", "IsAdvancing", "NodeGroupName", "Action"] + ["NodeGroup%dName" % k for k in range(10)]
    n = {}
    for s in base: n[crc(s)] = s
    for k in range(16):
        for s in ("Predicate%d", "Action%d", "Operand%d"): n[crc(s % k)] = s % k
    for p in props:
        n[crc(p + "NumChunks")] = p + "NumChunks"
        for k in range(8):
            n[crc("%s%dIsLiteral" % (p, k))] = "%s%dIsLiteral" % (p, k)
            n[crc("%s%dValue" % (p, k))] = "%s%dValue" % (p, k)
    return n
NAMES = _names()

def parse(d):
    """[(class, {field name or '#crc': (type, value)})] in file order"""
    if d[:4] != b"RAEG": raise ValueError("not a GEARS file")
    major, minor, n = struct.unpack_from("<HHI", d, 4)
    o, objs = 12, []
    for _ in range(n):
        nl, nf = struct.unpack_from("<2I", d, o); o += 8
        cls = d[o:o + nl].split(b"\0")[0].decode("latin-1"); o += nl
        f = {}
        for _ in range(nf):
            t, h, sz = struct.unpack_from("<3I", d, o); o += 12
            raw = d[o:o + sz]; o += sz
            if t == 0: v = raw.split(b"\0")[0].decode("latin-1")
            elif t in (1, 2): v = struct.unpack_from("<i", raw)[0]
            elif t == 3: v = struct.unpack_from("<f", raw)[0]
            elif t == 4: v = struct.unpack_from("<4f", raw)
            else: v = raw
            f[NAMES.get(h, "#%08x" % h)] = (t, v)
        objs.append((cls, f))
    return objs

def arg(f, p):
    """an argument expression: [(is_literal, type, value)]; [] if the property is missing"""
    if p + "NumChunks" not in f: return []
    out = []
    for k in range(f[p + "NumChunks"][1]):
        lit = f.get("%s%dIsLiteral" % (p, k), (1, 1))[1]
        t, v = f.get("%s%dValue" % (p, k), (0, ""))
        out.append((lit != 0, t, v))
    return out

if __name__ == "__main__":
    sys.path.insert(0, os.path.dirname(__file__))
    import viv
    b = open(os.path.join(sys.argv[1], "level.viv"), "rb").read()
    for n, o, s in viv.read_entries(b):
        if n.lower() == sys.argv[2].lower():
            for cls, f in parse(b[o:o + s]):
                print("==", cls)
                for k, (t, v) in f.items():
                    if k != "EditorOpaqueData": print("   %s t%d %r" % (k, t, v))
