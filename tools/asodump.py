import struct, sys
import os; sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); from anim import oaat
NAMES = ["AnimationOperation","CompoundOperation","SequenceOperator","SimpleOperand","MessageOperation","RandomOperator",
 "WeightedOperand","SelectionOperator","ScriptOperator","ScriptExOperator","LinearBlendOperator","LinearBlendExOperator",
 "MatrixBlendOperator","MatrixBlendOperand","TurnOperand","MotionScaleOperator","AuthoredTransitionOperator",
 "TransitionOperation","SelectionOperand","ParallelOperator","LoopOperator","SyncOperator","MirrorOperator"]
TAG = {oaat("EALA::Character::" + c): c for c in NAMES}
b = open(sys.argv[1], 'rb').read()
u32 = lambda a: struct.unpack_from('<I', b, a)[0]
f32 = lambda a: struct.unpack_from('<f', b, a)[0]
def cstr(a):
    e = b.index(b'\0', a); return b[a:e].decode('latin-1')
def expr(a):  # expression struct: +0 name off, +4 len?, +0xc chunk off, +0x10 size
    try: return cstr(u32(a)) + f"[{u32(a+0xc):x}+{u32(a+0x10):x}]"
    except Exception: return '?'
def node(a, d):
    p = '  ' * d; c = TAG.get(u32(a), hex(u32(a)))
    if c == 'AnimationOperation':
        print(p + f"Anim {u32(a+0x10):08x} loops {u32(a+4)}..{u32(a+8)} start {f32(a+0xc):.2f} ev {struct.unpack_from('<H',b,a+0x2c)[0]}"); return
    if c in ('SimpleOperand','WeightedOperand','TurnOperand','MatrixBlendOperand','SelectionOperand'):
        extra = ' '.join(f"{u32(a+o):08x}" for o in (8, 0xc))
        print(p + f"{c} {extra}"); node(u32(a+4), d+1); return
    if c == 'MessageOperation': print(p + 'Msg ' + cstr(a+4)); return
    if c == 'CompoundOperation':
        n = u32(a+4); op = u32(a+8); oc = TAG.get(u32(op), hex(u32(op)))
        info = ''
        if oc in ('LinearBlendOperator', 'LinearBlendExOperator', 'MotionScaleOperator', 'SelectionOperator', 'ScriptOperator', 'ScriptExOperator', 'AuthoredTransitionOperator'):
            info = ' e1=' + expr(op+4) + ' e2=' + expr(op+0x1c) + ' e3=' + expr(op+0x34)
            raw = ' '.join(f"{u32(op+o):08x}" for o in range(0x4c, 0x4c+4*min(2*n+1, 16), 4))
            info += ' raw4c: ' + raw
        print(p + f"Compound[{n}] {oc}{info}")
        for i in range(n): node(u32(a+0xc+4*i), d+1)
        return
    print(p + c + ' ' + ' '.join(f"{u32(a+o):08x}" for o in range(4, 0x20, 4)))
for i in range(u32(0x24)):
    e = u32(0x28 + 4*i); name = cstr(u32(e+8))
    if len(sys.argv) > 2 and name not in sys.argv[2:]: continue
    print('==', name); node(u32(e+4), 1)
