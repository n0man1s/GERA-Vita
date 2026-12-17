#!/usr/bin/env python3
"""What each .aso entry gives the listener it is played with. The engine's routing: a MessageOperation
goes up the parents to the first node with a listener (the Play's root, +0x10); both kinds of
TransitionOperation keep it (fade 0: made under the transition's parent; a fade: the new root
gets the inherited listener). A root that stops is re-made without one
and only calls the provider's. Outcomes over every branch (Random / Selection / Script):
  MSG      a message reaches the listener (the first one: a held MessageOperation never stops)
  STOP     the root stops with no message (the original loops it silently)
  FOREVER  plays forever with no message (an animation with loops < 1, a transition into such an entry)
Usage: asomsgsurvey.py <DATA dir> [file-substring] [-a: all entries, not only those that can miss a message]"""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from anim import oaat
from viv import read_entries
N = ["AnimationOperation", "CompoundOperation", "SequenceOperator", "SimpleOperand", "MessageOperation", "RandomOperator",
     "WeightedOperand", "SelectionOperator", "ScriptOperator", "ScriptExOperator", "LinearBlendOperator",
     "LinearBlendExOperator", "MatrixBlendOperator", "MatrixBlendOperand", "TurnOperand", "MotionScaleOperator",
     "AuthoredTransitionOperator", "TransitionOperation", "SelectionOperand", "ParallelOperator", "LoopOperator",
     "SyncOperator", "MirrorOperator"]
TAG = {oaat("EALA::Character::" + c): c for c in N}
ENDS = 'ENDS'
class F:
    def __init__(s, b):
        s.b = b; s.u32 = lambda a: struct.unpack_from('<I', b, a)[0]; s.memo = {}; s.unknown = set()
        s.names = []
        for i in range(s.u32(0x24)):
            e = s.u32(0x28 + 4 * i); s.names.append(b[s.u32(e + 8):b.index(b'\0', s.u32(e + 8))].decode('latin-1'))
    def root(s, i):
        return s.u32(s.u32(0x28 + 4 * i) + 4)
    def entry(s, i, stack):              # an entry as a played root: ENDS becomes STOP
        r = set()
        for o in s.node(s.root(i), stack + (i,)): r.add('STOP' if o == ENDS else o)
        return r
    def node(s, a, stack):
        u32 = s.u32; c = TAG.get(u32(a))
        if c in ('SimpleOperand', 'WeightedOperand', 'TurnOperand', 'MatrixBlendOperand', 'SelectionOperand'):
            return s.node(u32(a + 4), stack)
        if c == 'AnimationOperation':
            lmin, lmax = struct.unpack_from('<ii', s.b, a + 4)
            out = set()
            if lmin < 1: out.add('FOREVER')
            if lmax >= 1: out.add(ENDS)
            return out
        if c == 'MessageOperation': return {'MSG'}
        if c == 'TransitionOperation':
            idx, fade = u32(a + 4), u32(a + 8)
            if idx in stack: return {'CYCLE'}
            if idx >= len(s.names): return {'BADIDX'}
            if fade:                     # always playing; the new root has the listener
                return s.entry(idx, stack)
            return s.node(s.root(idx), stack + (idx,))   # made in place: its own outcome, the sequence goes on after it
        if c != 'CompoundOperation': s.unknown.add(c or hex(u32(a))); return {ENDS}
        n, op = u32(a + 4), u32(a + 8); oc = TAG.get(u32(op))
        kids = [u32(a + 0xc + 4 * i) for i in range(n)]
        if oc == 'SequenceOperator':
            outs = {ENDS}
            for k in kids:
                nxt = set()
                for o in outs:
                    if o != ENDS: nxt.add(o)
                if ENDS in outs: nxt |= s.node(k, stack)
                outs = nxt
            return outs
        if oc in ('RandomOperator', 'SelectionOperator', 'ScriptOperator', 'ScriptExOperator', 'AuthoredTransitionOperator'):
            r = set()
            for k in kids: r |= s.node(k, stack)
            return r
        if oc in ('LinearBlendOperator', 'LinearBlendExOperator', 'MatrixBlendOperator', 'ParallelOperator', 'SyncOperator'):
            r = set()
            for k in kids: r |= s.node(k, stack)
            if 'MSG' in r: return {'MSG'} | (r - {ENDS})     # (messages of any operand are reached)
            return r
        if oc == 'MotionScaleOperator': return s.node(kids[1], stack) if len(kids) > 1 else {ENDS}
        if oc in ('MirrorOperator',): return s.node(kids[0], stack)
        if oc == 'LoopOperator':
            r = s.node(kids[0], stack)
            return {('FOREVER' if o == ENDS else o) for o in r}
        s.unknown.add(oc); return {ENDS}
root = sys.argv[1]; args = [x for x in sys.argv[2:] if not x.startswith('-')]; flt = args[0] if args else ''
ALL = '-a' in sys.argv
done = set()
for dp, dn, fn in os.walk(root):
    for f in sorted(fn):
        p = os.path.join(dp, f); items = []
        if f.endswith('.viv'):
            b = open(p, 'rb').read(); items = [(n, b[o:o + s]) for n, o, s in read_entries(b) if n.lower().endswith('.aso')]
        elif f.lower().endswith('.aso'): items = [(f, open(p, 'rb').read())]
        for n, d in items:
            if n in done or flt.lower() not in n.lower(): continue
            done.add(n); A = F(d); rows = []
            for i, nm in enumerate(A.names):
                o = A.entry(i, ())
                if ALL or o != {'MSG'}: rows.append(f"    {nm}: {'/'.join(sorted(o))}")
            if rows: print(n + (f"  (unknown {sorted(A.unknown)})" if A.unknown else '')); print('\n'.join(rows))
