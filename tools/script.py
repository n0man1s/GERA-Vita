#!/usr/bin/env python3
"""Reference for GERA's level script (port/src/world/eagl_script.c) and the door / animation-component behaviour it drives
(port/src/world/eagl_obj.c), as the Xbox executable runs them.

  script.py <level dir> <gera.log>     replays the "st" step trace of a GERA_WALK_TEST run (the feet the script saw
                                       each step, and dt) and prints the events in the format of the Vita's
                                       "[script f<frame>]" lines; compare with the log's own lines.
  script.py <level dir>                lists the level's script objects and spawners

Messages: user messages = CRC-32 of a string, broadcast; group messages = MSGID enum index, taken by objects that
share a Group with the sender; telegrams = proximity enter / exit and streaming "chunk ready" to one object.
Floats that decide a frame (animation time) are float32 as on the Vita."""
import sys, os, math, struct, zlib, re
import numpy as np
import viv, stream, bpd as bpdmod, lfc as lfcmod, anim, objects, gear, particle

F32 = np.float32
MSGID = {0: "MSGID_Initialize", 4: "MSGID_CreateGroupByID", 50: "MSGID_CompartmentCreate", 51: "MSGID_CompartmentDelete",
         52: "MSGID_Deactivate", 53: "MSGID_Activate", 380: "MSGID_ObjectiveSequenceNext", 3: "MSGID_NonVisDestructDirect", 5: "MSGID_Ping", 28: "MSGID_IDied", 43: "MSGID_CommitSuicide", 78: "MSGID_BlowUpOther01", 99: "MSGID_CreateBrokenById", 126: "MSGID_CommitForcedDeath", 127: "MSGID_CommitForcedDeathGroup", 130: "MSGID_CommitForcedDeathHearingGroup", 255: "MSGID_Detonate", 395: "MSGID_Reset"}
CREATE, CCREATE, CDELETE, DEACT, ACT, OBJNEXT, RESET = 4, 50, 51, 52, 53, 380, 395
crc = lambda s: zlib.crc32(s.encode("latin-1"))

def lfc_int(d, name, default=0):
    """a levelfile.lfc attribute {CRC-32 of the name, type 1 int, count 1, value} (LEVELSPECIFICDATA tuning)"""
    h = crc(name)
    for o in range(0, len(d) - 15, 4):
        a, t, n, v = struct.unpack_from("<4I", d, o)
        if a == h and t in (1, 2) and n == 1: return v
    return default

def lfc_ints(d, name, maxn=4):
    """a levelfile.lfc attribute's int values {CRC-32 of the name, type 1, count, values}: the first found, or None"""
    h = crc(name)
    for o in range(0, len(d) - 15, 4):
        a, t, n, v = struct.unpack_from("<4I", d, o)
        if a == h and t == 1 and 1 <= n <= 64: return list(struct.unpack_from("<%dI" % min(n, maxn), d, o + 12))
    return None

def mesh_defs(d):
    """the MESHPARTICLES objects of levelfile.lfc: {ObjectType: (Priority, SystemLife clamped at 0)}, the first of a CRC"""
    n, tab = struct.unpack_from("<2I", d, 8); out = {}
    for i in range(n):
        ch, na, off = struct.unpack_from("<3I", d, tab + 12 * i)
        if ch != crc("MESHPARTICLES"): continue
        a = {}
        for k in range(na):
            ro, = struct.unpack_from("<I", d, off + 4 * k)
            ah, t, cnt, v = struct.unpack_from("<4I", d, ro)
            a[ah] = v
        t = a.get(crc("ObjectType"), 0)
        pr = struct.unpack("<i", struct.pack("<I", a.get(crc("Priority"), 0)))[0]
        sl = struct.unpack("<f", struct.pack("<I", a.get(crc("SystemLife"), 0)))[0]
        out.setdefault(t, (pr, 0.0 if sl < 0.0 else sl))
    return out

class MeshSys:
    """a mesh particle system as the script sees it (eagl_mpart.c): infinite, stop"""
    def __init__(self, infinite): self.infinite, self.stopped = infinite, False
    def set_matrix(self, M): pass
    def orient(self, p): pass                                          # answers 0
    def stop(self): self.stopped = True

class Level:
    def __init__(self, d):
        b = open(os.path.join(d, "level.viv"), "rb").read()
        self.files = {n: b[o:o + s] for n, o, s in viv.read_entries(b)}
        self.B = bpdmod.Bpd(self.files[[n for n in self.files if n.endswith("_P.bpd")][0]])
        self.lfc = self.files["levelfile.lfc"]
        cb = open(os.path.join(d, "comp.viv"), "rb").read() if os.path.exists(os.path.join(d, "comp.viv")) else b""
        self.stream_info, self.nchunks = stream.viv_info({n: cb[o:o + s] for n, o, s in viv.read_entries(cb)}) if cb else ("", 0)
        self.bank = anim.Bank(open(os.path.join(d, "anim.bnk"), "rb").read())
        B = self.B
        self.names = {}
        for s in B.strs:
            if s: self.names.setdefault(crc(s), s)
        self.names.setdefault(crc("ChangeFog"), "ChangeFog")        # FogParams' own message
        self.cls = {n: (p, sz) for n, p, sz in B.classes}
    def field(self, o, name):
        """(type, file offset of the value) searching the class and its parents"""
        h, c = crc(name), o["cls"]
        while c in self.cls:
            p, _ = self.cls[c]
            nm, size, parent, nf = struct.unpack_from("<4I", self.B.d, p)
            for k in range(nf):
                fh, t, off = struct.unpack_from("<3I", self.B.d, p + 16 + 12 * k)
                if fh == h: return t, o["off"] + 0x3c + off
            c = self.B.strs[parent] if 0 < parent < len(self.B.strs) else None
        return None
    def i32(self, o, name, d=0):
        f = self.field(o, name); return struct.unpack_from("<i", self.B.d, f[1])[0] if f else d
    def f32(self, o, name, d=0.0):
        f = self.field(o, name); return float(struct.unpack_from("<f", self.B.d, f[1])[0]) if f else d
    def str(self, o, name):
        f = self.field(o, name)
        if not f: return ""
        i = struct.unpack_from("<I", self.B.d, f[1])[0]
        return self.B.strs[i] if i < len(self.B.strs) else ""
    def mcrc(self, o, name):
        s = self.str(o, name); return crc(s) if s else 0
    def lst(self, o, name, types=(6,)):
        f = self.field(o, name)
        if not f or f[0] not in types: return []
        off = struct.unpack_from("<I", self.B.d, f[1])[0]
        if off == 0xFFFFFFFF or off + 4 > len(self.B.d): return []
        n = struct.unpack_from("<I", self.B.d, off)[0]
        if off + 4 + 4 * n > len(self.B.d): return []
        return list(struct.unpack_from(f"<{n}I", self.B.d, off + 4))
    def cname(self, c): return self.names.get(c, "#%08x" % c)

def in_volume(L, o, v, p):
    """(box:, in the instance's axes)"""
    vt, r, cb, ct, box = v
    d = [F32(p[a] - o["pos"][a]) for a in range(3)]          # float32 as the C (and the engine)
    sq = lambda a: F32(d[a] * d[a])
    rr = F32(r * r)
    if vt == 0: return F32(F32(sq(0) + sq(1)) + sq(2)) <= rr
    if vt == 1: return F32(sq(0) + sq(1)) <= rr and d[2] <= ct and cb <= d[2]
    if vt == 2:
        R = o["rot"]
        for a in range(3):
            l = F32(F32(F32(F32(R[a * 3] * d[0]) + F32(R[a * 3 + 1] * d[1]))) + F32(R[a * 3 + 2] * d[2])); h = abs(box[a])
            if l > h or l < -h: return False
        return True
    return False

def volume(L, o):
    if not L.field(o, "VolumeType"): return None
    return (L.i32(o, "VolumeType"), L.f32(o, "Radius"), L.f32(o, "CylinderBottom"), L.f32(o, "CylinderTop"),
            (L.f32(o, "BoxX"), L.f32(o, "BoxY"), L.f32(o, "BoxZ")))

# ------------------------------------------------------------------ animation requests (eagl_obj.c "Request")
class Request:
    """a flattened .aso entry: AnimationOperations played in turn (MessageOperations pass); done when the last
    finished. Float32 time as the C Playback (eagl_play_advance / eagl_play_done)."""
    def __init__(self, steps, have):
        self.steps, self.step, self.active, self.done, self.told = steps, 0, have, not have, False
        self.pb = None; self.fired = []
        if have: self.next()
    def next(self):
        while self.step < len(self.steps):
            dur, loops, ev = self.steps[self.step]
            if dur is None: self.step += 1; continue        # message, or animation missing from the bank
            self.pb = dict(elapsed=F32(0), end=F32(F32(dur) * F32(loops)), forever=loops < 1, D=F32(dur), ev=ev,
                           last=F32(0), on=False)
            return
        self.done = True
    def window(self, p, fr, to, p4):                       # (eagl_anim.c ev_window)
        if to == fr and p["on"]: return
        end = F32(3.4e38) if p["forever"] else p["end"]
        for pas in (0, 1):
            if pas == 1 and not (fr >= to and p4 < end and p["D"] < end): break
            for f, ty, val in p["ev"]:
                ok = f <= to if pas else ((fr < f or not p["on"]) and f <= to) if fr < to else (fr < f or not p["on"])
                if ok: self.fired.append((ty, val))
    def events(self, p):                                   # (eagl_anim.c eagl_play_events)
        if not p["ev"] or (p["last"] == p["elapsed"] and p["on"]): return
        eps = float(F32(0.001)); cur, last, D = p["elapsed"], p["last"], p["D"]
        frame = lambda t: int(math.floor(math.fmod(t, float(D)) * 30.0))
        if D > 0:
            if not (F32(cur - last) <= D):
                p4 = F32(float(last) + eps); to = int(math.floor(float(D) * 30.0))
                self.window(p, frame(float(last) + eps), to, p4)
                for _ in range(1, int(F32(F32(cur - last) / D))): self.window(p, 0, to, p4)
                self.window(p, 0, frame(float(cur) + eps), p4)
            else: self.window(p, frame(float(last) + eps), frame(float(cur) + eps), D)
        p["last"] = cur; p["on"] = True
    def update(self, dt):
        if not self.active or self.told: return False
        if not self.done:
            p = self.pb; p["elapsed"] = F32(p["elapsed"] + F32(dt))
            if not p["forever"] and p["end"] <= p["elapsed"]: p["elapsed"] = p["end"]
            self.events(p)
            if not p["forever"] and p["end"] <= F32(p["elapsed"] + F32(1e-6)):
                self.step += 1; self.next()
        if self.done: self.told = True; return True
        return False

def aso_steps(L, ref):
    """(have, [(duration or None, loops)]) of a .bpd animation reference "path/file:Entry" """
    if not ref or ":" not in ref: return False, []
    path, entry = ref.rsplit(":", 1)
    fn = re.split(r"[\\/]", path)[-1] + ".aso"
    f = next((L.files[n] for n in L.files if n.lower() == fn.lower()), None)
    if f is None: return False, []
    A = anim.aso(f)
    if entry not in A: return False, []
    node = A[entry]; ops = node["operands"] if node["op"] == "CompoundOperation" else [node]
    out = []
    for op in ops:
        if op["op"] == "AnimationOperation":
            a = L.bank.animation(op["anim"]) if L.bank else None
            lo, hi = op["loops"]
            out.append((a.duration if a else None, lo, op.get("ev", [])))   # 1_10: min == max for every door and lift
        else: out.append((None, 0, []))
    return True, out

# ------------------------------------------------------------------ placed objects with behaviour or a lifetime
class Obj:
    pass

def placed_objects(L):
    """the objects eagl_obj.c keeps (in its order): BasicDoors, composites with a SkeletalAnimationComponent, and
    any instance whose TriggerClass is not StartOnInitialize or that has a SuicideMessage"""
    B = L.B
    lib = objects.library(L.lfc)
    byname = {o["name"]: o for o in B.objs}
    NB = {zlib.crc32(s.encode()): s for s in B.strs}; NB.update(lfcmod.names())
    def crp(o, depth=0):
        f = bpdmod.fields(B, o, NB).get("ChildType")
        if not f or not (0 < f[1] < len(B.strs)) or depth > 3: return None
        s = B.strs[f[1]]
        if s.lower().endswith(".crp"): return s
        return crp(byname[s], depth + 1) if s in byname else None
    def sac_of(o):
        ct = L.str(o, "ChildType")
        for i, d in enumerate(B.objs):
            if d["name"] != ct: continue
            if not d["cls"].endswith("Def"): return None
            for k in range(i - 1, -1, -1):
                if B.objs[k]["cls"].endswith("Def") and len(B.objs[k]["cls"]) > 3: break
                if B.objs[k]["cls"] == "SkeletalAnimationComponent": return B.objs[k]
            return None
        return None
    gdc = {}                                                       # def name -> its GagDirectorComponents (ObjectDefBinding)
    pcs = set()                                                    # defs with a ParticleComponent: kept (with their pose)
    for i, o in enumerate(B.objs):
        if o["cls"] == "GagDirectorComponent": gdc.setdefault(L.str(o, "ObjectDefBinding"), []).append(i)
        if o["cls"] == "ParticleComponent": pcs.add(L.str(o, "ObjectDefBinding"))
    out = []
    for i, o in enumerate(B.objs):
        if o["cls"].endswith("Def"): continue
        c = crp(o)
        if not c: continue
        base = re.split(r"[\\/]", c)[-1][:-4]
        ent = lib.get(zlib.crc32(base.encode()))
        if not ent or ent[0] not in ("STATICOBJECT", "SKELETALCOMPOSITEOBJECT"): continue
        tc = L.str(o, "TriggerClass")
        managed = (tc and tc != "StartOnInitialize") or bool(L.str(o, "SuicideMessage"))
        if ent[0] == "STATICOBJECT" and o["cls"] == "TweakableExplodingMech": managed = True   # always an object (eagl_obj.c)
        if ent[0] == "STATICOBJECT" and tc and (ent[1].get("Collision") or (o["cls"] in ("AnimatedMovingMech", "BasicNeutralObject")
                and L.i32(o, "HasCollision", 1) != 0)): managed = True   # a script and collision (eagl_obj.c)
        if ent[0] == "STATICOBJECT":
            ctl = None
        else:
            if ent[1].get("Skeleton") not in L.files: continue
            sac = sac_of(o)
            ctl = "door" if o["cls"] == "BasicDoor" else "sac" if sac else None
        gd = gdc.get(L.str(o, "ChildType"), []) if ent[0] == "SKELETALCOMPOSITEOBJECT" else []
        pc = ent[0] == "SKELETALCOMPOSITEOBJECT" and L.str(o, "ChildType") in pcs
        if not ctl and not managed and not gd and not pc: continue
        ob = Obj(); ob.o, ob.inst, ob.name, ob.ctl, ob.alive = o, i, o["name"], ctl, True
        ob.first, ob.req, ob.inside, ob.players, ob.working = bool(ctl), None, False, 0, False
        ob.gdcs, ob.gag_anim, ob.gag_dir = gd, False, None
        ob.composite = ent[0] == "SKELETALCOMPOSITEOBJECT"            # its suicide sends 0x50 to its spawner
        if ctl == "door":
            F = ["StayOpenAnimation", "StayClosedAnimation", "OpenAnimation", "CloseAnimation"]
            ob.anims = [aso_steps(L, L.str(o, f)) for f in F]
            ob.locked = ob.start_locked = L.i32(o, "StartLocked") != 0; ob.start_opened = L.i32(o, "StartOpened") != 0
            ob.on_player = L.i32(o, "OpenOnPlayerProximity") != 0; ob.vol = volume(L, o)
            ob.lock_crc, ob.unlock_crc = L.mcrc(o, "LockMessage"), L.mcrc(o, "UnlockMessage")
            ob.state = "Closed"
        if ctl == "sac":
            ob.work = aso_steps(L, L.str(sac, "WorkAnimation")); ob.idle = aso_steps(L, L.str(sac, "IdleAnimation"))
            ob.work_on = L.i32(sac, "StartWorkAnimationOn"); ob.interruptible = L.i32(sac, "Interruptible") != 0
            ob.suicide_done = L.i32(sac, "SuicideOnWorkAnimComplete") != 0; ob.start_crc = L.mcrc(sac, "StartWorkAnimation")
        out.append(ob)
    return out

# ------------------------------------------------------------------ the script (eagl_script.c)
class Ent:
    pass

ACTION_NAME = ("Shoot", "Reload", "Grenade", "Action", "ActionL", "ActionR", "ActivateScope", "ActivateEye", "Move", "Strafe",
               "Turn", "AimUpDown", "Shield", "MRI", "Hack", "EyeThrow", "Crouch", "Melee", "Accept", "Cancel")

TRIGGERS = ("Objective_Master", "ObjectiveSequence", "Waypoint", "SavePoint", "SwitchLevelTrigger", "DirectDamageTrigger", "DisableMultiSpawnTrigger", "InGameMessage",
            "PathFinderTrigger", "AmbienceTrigger", "AsyncBankLoadTrigger", "SoundDefTrigger", "SoundBussTrigger",
            "CompartmentVisibilityTrigger", "FogParams", "SkyboxTrigger", "VaporizeNPCTrigger", "WarpMovieArenaTrigger",
            "ClearDumpObjectsTrigger", "CameraShakeTrigger", "AttachObjectTrigger", "BroadcastZone", "PlaySoundOnNPC_Trigger")

class Script:
    def __init__(self, L):
        self.L, self.frame, self.depth, self.out = L, 0, 0, []
        self.offer = -1
        self.st = stream.Stream(L.stream_info, L.nchunks, self.st_group, self.st_ready, self.log)
        self.objs = placed_objects(L)
        by_inst = {ob.inst: k for k, ob in enumerate(self.objs)}
        self.e, self.obj_ent, self.igm_names = [], {}, set()
        cnt = {"ladder": 0, "zip": 0, "basic": 0, "csot": 0, "arena": 0, "airlock": 0, "spawn": 0, "enc": 0, "etrig": 0, "plt": 0, "squad": 0, "sbe": 0,
               "gag": 0, "gdc": 0, "act": 0, "trig": 0, "ptrig": 0, "pcomp": 0, "owp": 0, "parea": 0, "cso": 0}
        # the particle systems (tools/particle.py); their seeds come from the script's generator
        raw = particle.lfc_particles(L.lfc)
        self.parts = particle.Manager({t: particle.Def(a) for t, a in raw.items()}, self.rand_draw)
        self.mesh_defs = mesh_defs(L.lfc)                             # {ObjectType: (Priority, SystemLife)}
        # the mesh particle pool (eagl_mpart.c: LEVELSPECIFICDATA NumMeshParticleSystems, at least 10). The
        # hosts run no mesh-system updates (main.c's world update does: their emissions draw from the generator there),
        # so here a system is its pool slot, its creation draw and its SystemLife test
        nms = lfc_int(L.lfc, "NumMeshParticleSystems", 0); nms = nms - (1 << 32) if nms >= 1 << 31 else nms
        self.mesh_cap, self.mesh_used = (nms if nms > 9 else 10), 0
        self.player, self.owp, self.cur_wp, self.pinst = None, -1, -1, []
        self.gags, self.dirs, self.gag_timers, self.level_end = {}, [], [], None
        self.objectives, self.obj_max = [dict(text=0, done=False, bonus=False, shown=False) for _ in range(10)], 0
        self.npc_max, self.npc_count = lfc_int(L.lfc, "maxSoldiersInExistanceAtOnce"), 0
        self.start_cpts = lfc_ints(L.lfc, "Compartment")
        # viewport 0's CFog record as the level load sets it: colour bytes, start, end (float bits)
        fb = lambda n: F32(struct.unpack("<f", struct.pack("<I", lfc_int(L.lfc, n)))[0])
        self.fog = dict(rgb=[lfc_int(L.lfc, "FogColor_%s" % k) & 0xFF for k in "RGB"], start=fb("FogStart"), end=fb("FogEnd"))
        self.rng = [0xf22d0e56, 0x883126e9, 0xc624dd2f, 0x0702c49c, 0x9e353f7d, 0x6fdf3b64]
        self.gboxes, self.timers, self.free_timers, self.sco_timers = {}, [], list(range(16)), []
        self.timer_slots = [None] * 16
        for i, o in enumerate(L.B.objs):
            e = Ent(); e.o, e.inst, e.group, e.inside, e.vol, e.obj = o, i, L.lst(o, "Group"), False, None, -1
            c = o["cls"]
            if c == "BasicTrigger":
                e.type = "basic"; e.vol = volume(L, o)
                e.activatable, e.start_active = L.i32(o, "Activatable") != 0, L.i32(o, "StartActive") != 0
                e.oneshot = L.i32(o, "OneShot") != 0
                e.chk_act, e.chk_deact = L.i32(o, "CheckPlayerOnActivate") != 0, L.i32(o, "CheckPlayerOnDeactivate") != 0
                for a, f in (("on_enter", "OnPlayerEnter"), ("on_exit", "OnPlayerExit"), ("u_enter", "UserOnPlayerEnter"), ("u_exit", "UserOnPlayerExit")):
                    setattr(e, a, L.lst(o, f))
                e.enable, e.disable = L.mcrc(o, "EnableMessage"), L.mcrc(o, "DisableMessage")
                e.on_act, e.u_act = L.lst(o, "OnActivate"), L.lst(o, "UserOnActivate")
                e.active = not e.activatable or e.start_active
            elif c == "ContextSensitiveObjectTrigger":
                e.type = "csot"; e.vol = volume(L, o)
                for a, f in (("on_enter", "OnPlayerEnter"), ("on_exit", "OnPlayerExit"), ("u_enter", "UserOnPlayerEnter"),
                             ("u_exit", "UserOnPlayerExit"), ("on_act", "OnActivate"), ("u_act", "UserOnActivate")):
                    setattr(e, a, L.lst(o, f))
                e.onetime, e.act_timer = L.i32(o, "OneTimeUse") != 0, F32(L.f32(o, "ActivationTimer"))
                e.use_anim, e.text_key = L.i32(o, "eUseAnim"), L.i32(o, "ToyboxTextKey") & 0xFFFFFFFF
                e.act_crc, e.deact_crc = L.mcrc(o, "ActivateMessage"), L.mcrc(o, "DeactivateMsg")
                e.available, e.active, e.timer_vb = True, L.i32(o, "StartActive") != 0, F32(0)
                e.cs_zone = -1                                       # +0x68: linked by the first AI step
            elif c == "ContextSensitiveObject":                      # the zone (Init)
                e.type = "cso"; e.vol = volume(L, o)
                e.name_crc = L.mcrc(o, "CSOName")
                e.io_rot, e.io_rtime = L.i32(o, "ResetOnTimer") & 0xFF, F32(L.f32(o, "ResetTime"))
                e.io_ready = (L.i32(o, "StartActive") & 0xFF) != 0
                e.io_active, e.io_t = not e.io_ready, None
                if L.i32(o, "eInteractiveActionType") != 0:
                    self.log("%s: eInteractiveActionType %d (0x121d70 / 0x122000) not ported" % (o["name"], L.i32(o, "eInteractiveActionType")))
            elif c in ("LadderTrigger", "ZipLineTrigger"):           # (eagl_script.c)
                e.type = "zip" if c[0] == "Z" else "ladder"; e.vol = volume(L, o)
                e.text_key, e.use_anim, e.onetime = L.i32(o, "ToyboxTextKey") & 0xFFFFFFFF, 3 if c[0] == "Z" else 4, False
                e.lz_path = L.i32(o, "PathID")
                e.lz_on_enter = (L.i32(o, "StartOnEnter") & 0xff) != 0
                e.enable = L.mcrc(o, "EnableMessage") if c[0] == "L" else 0
                e.active = True if c[0] == "Z" else (L.i32(o, "StartActive") & 0xff) != 0
            elif c == "ArenaTrigger":
                e.type = "arena"; e.vol = volume(L, o)
                e.chunk = [L.i32(o, "Chunk1"), L.i32(o, "Chunk2"), L.i32(o, "Chunk3")]
                a, b, cc = e.chunk
                e.mode = (1 if a == cc else 2) if a == b else (3 if a != cc and b != cc else 2)
                e.first, e.all, e.unloaded = L.lst(o, "OnFirstChunkLoaded"), L.lst(o, "OnAllChunksLoaded"), L.lst(o, "OnArenaUnloaded")
            elif c == "AirlockTrigger":
                e.type = "airlock"; e.vol = volume(L, o)
                e.chunk = [L.i32(o, "Chunk")]
                e.loaded, e.unloaded = L.lst(o, "OnAirlockLoaded"), L.lst(o, "OnAirlockUnloaded")
            elif c == "Encounter":
                e.type = "enc"; self.enc_init(e)
            elif c == "EncounterTrigger":
                e.type = "etrig"; e.vol = volume(L, o); self.etrig_init(e)
            elif c == "PlayerLocationTrigger":
                e.type = "plt"; e.vol = volume(L, o); e.name_crc = crc(o["name"])
            elif c == "SquadDef":
                e.type = "squad"; self.squad_init(e)
            elif c == "GagTrigger":
                e.type = "gag"; e.vol = volume(L, o); self.gag_init(e)
            elif c in TRIGGERS:
                e.type = "trig"; e.vol = volume(L, o); self.trig_init(e)
            elif c in ("SpriteParticleSystem", "MultipleSpriteParticleSystem", "DelayedMultipleSpriteParticleSystem", "MeshParticleSystem"):
                e.type = "ptrig"
                e.pmode = 0 if c == "SpriteParticleSystem" else 2 if c == "MeshParticleSystem" else 1
                e.pdelay, e.alias = F32(L.f32(o, "DelayInSeconds")), L.i32(o, "Sound") & 0xFFFFFFFF
                if e.alias == crc("none"): e.alias = 0
                e.act_crc, e.deact_crc, e.react_crc = L.mcrc(o, "ActivateMsg"), L.mcrc(o, "DeactivateMsg"), L.mcrc(o, "ReactivateMsg")
                e.start_active, e.pact, e.ph, e.ptm = L.i32(o, "ActivateOnStart") & 0xFF, False, [], []
            elif c == "ParticleArea":                              # (init), table
                e.type = "parea"; e.vol = volume(L, o)
                e.pa_on = L.i32(o, "StartEnabled") & 0xFF; e.pa_player = L.i32(o, "SpawnOnPlayerEnter") & 0xFF
                e.alias = L.i32(o, "Sound") & 0xFFFFFFFF
                e.act_crc, e.deact_crc = L.mcrc(o, "EnableMessage"), L.mcrc(o, "DisableMessage")
            elif c == "ParticleComponent":
                e.type = "pcomp"; e.soi = L.i32(o, "StartOnInitialize") & 0xFF
                e.start_crc, e.stop_crc = L.mcrc(o, "StartMessage"), L.mcrc(o, "StopMessage")
            elif c == "ObjectiveWaypointParticles":
                e.type = "owp"; self.owp = len(self.e)
            elif c == "GagDirectorComponent":
                e.type = "gdc"; self.gdc_init(e)
            elif c.startswith("Action_"):
                e.type = "act"; self.act_init(e)
            elif L.str(o, "TriggerClass") == "StartByEncounter":
                e.type = "sbe"; e.obj = by_inst.get(i, -1); self.sbe_init(e)
                if e.obj >= 0: self.obj_ent[e.obj] = len(self.e)
            else:
                if i not in by_inst: continue
                tc = L.str(o, "TriggerClass")
                e.type, e.obj, e.count, e.active178, e.pending, e.create_at = "spawn", by_inst[i], 1, True, False, -1
                e.smode = {"StartByIdObject": 0, "StartOnUserMessage": 2}.get(tc, 1)
                if tc == "StartByEncounter": e.smode = -1
                e.som, e.suicide = L.lst(o, "StartOnUserMessage"), L.mcrc(o, "SuicideMessage")
                e.state = "wait"; e.cgbi = e.smode == 0
                self.obj_ent[e.obj] = len(self.e)
            cnt[e.type] += 1
            self.e.append(e)
        created = waiting = 0
        for e in self.e:
            if e.type == "sbe" and e.obj >= 0: self.objs[e.obj].alive = False
            if e.type != "spawn": continue
            if e.smode == 1: e.count -= 1; e.state = "created"; created += 1
            else: self.objs[e.obj].alive = False; waiting += 1
        zm = {}                                                    # the zones' map by CSOName's CRC (the last wins)
        for i, e in enumerate(self.e):
            if e.type == "cso" and e.name_crc: zm[e.name_crc] = i
        self.io_map, self.io_linked = [zm[k] for k in sorted(zm)], False
        self.log("level script: %d BasicTrigger, %d ContextSensitiveObjectTrigger, %d ArenaTrigger, %d AirlockTrigger, %d spawners (%d created at start, %d waiting)"
                 % (cnt["basic"], cnt["csot"], cnt["arena"], cnt["airlock"], cnt["spawn"], created, waiting))
        # the creation telegram 0x4e to every object in .bpd order: encounters list their squads, the
        # StartByEncounter spawners join their squad
        for i, e in enumerate(self.e):
            if e.type == "enc": self.enc_squads(i, e)
            elif e.type == "sbe": self.sbe_join(i, e)
        self.log("encounters: %d Encounter, %d EncounterTrigger, %d PlayerLocationTrigger, %d squads, %d StartByEncounter (soldier limit %d)"
                 % (cnt["enc"], cnt["etrig"], cnt["plt"], cnt["squad"], cnt["sbe"], self.npc_max))
        self.gags_build()
        self.log("gags: %d GagTrigger, %d GagDirectorComponent, %d actions in %d gags; %d other triggers"
                 % (cnt["gag"], cnt["gdc"], cnt["act"], len(self.gags), cnt["trig"]))
        self.log("particles: %d particle triggers, %d particle components, %d particle areas, %s"
                 % (cnt["ptrig"], cnt["pcomp"], cnt["parea"], "waypoint markers" if self.owp >= 0 else "no waypoint markers"))
        for e in self.e:
            if e.type == "trig" and e.o["cls"] == "DirectDamageTrigger" and L.i32(e.o, "StartActive") & 0xFF: self.ddt_state(e, True)
            if e.type == "trig" and e.o["cls"] == "Objective_Master": self.obj_master_init(e)
            if e.type == "ptrig" and e.start_active: self.ptrig_activate(e, False)   # Init: ActivateOnStart
        for k, ob in enumerate(self.objs):                         # objects alive at the start: their components
            if ob.alive: self.gdc_attach(k)
        # the mechanics (eagl_script.c: TweakableExplodingMech's scripts; their behaviour is not in this reference)
        nm = [e for e in self.e if e.type == "spawn" and e.o["cls"] == "TweakableExplodingMech"]
        self.log("mechanics: %d TweakableExplodingMech (%d at the start)" % (len(nm), sum(1 for e in nm if e.state == "created" and self.objs[e.obj].alive)))

    def log(self, s): self.out.append("[script f%d] %s" % (self.frame, s))

    # -------- sending
    def broadcast(self, kind, mid, sender, arg=0, xg=None, frm=None):
        if self.depth > 32: self.log("message nesting too deep, dropped"); return
        if frm is None: frm = self.e[sender].o["name"] if sender >= 0 else "-"
        if kind == "user": self.log("%s sends '%s'" % (frm, self.L.cname(mid)))
        elif xg is not None:
            n = MSGID.get(mid)
            self.log("%s sends %s to group #%08x" % (frm, n if n else "MSGID #%d" % mid, xg))
        else:
            n = MSGID.get(mid)
            if n and mid in (CCREATE, CDELETE): self.log("%s sends %s (chunk %d%s)" % (frm, n, arg & 0x7FFFFFFF, ", airlock" if arg < 0 else ""))
            elif n: self.log("%s sends %s" % (frm, n))
            else: self.log("%s sends MSGID #%d" % (frm, mid))
        self.depth += 1
        m = (kind, mid, sender, arg, xg)
        for i, e in enumerate(self.e): self.deliver(i, e, m)
        self.depth -= 1
    def send_user(self, l, sender):
        for c in l: self.broadcast("user", c, sender)
        return len(l) > 0
    def send_group(self, l, sender):
        for c in l: self.broadcast("group", c & 0xFFFF, sender)
        return len(l) > 0

    # -------- groups
    def gmatch(self, m, e):                                        # the sender's groups, else the message's group
        if m[2] < 0: return m[4] is not None and m[4] in e.group
        return any(g in e.group for g in self.e[m[2]].group)
    def gmatch_ns(self, m, e, ns=0x10000):
        has = lambda l: any((g & 0xFFFF0000) == ns for g in l)
        if m[2] < 0: return m[4] is not None and has(e.group) and ((m[4] ^ ns) & 0xFFFF0000) == 0 and m[4] in e.group
        sg = self.e[m[2]].group
        return has(e.group) and has(sg) and any(g in e.group for g in sg)

    def deliver(self, i, e, m):
        kind, mid, sender, arg, xg = m
        if e.type == "basic":
            if e.active:
                if (kind == "user" and e.disable and mid == e.disable) or (kind == "group" and mid == DEACT and self.gmatch(m, e)): self.bt_deactivate(i, e)
            else:
                if (kind == "user" and e.enable and mid == e.enable) or (kind == "group" and mid == ACT and self.gmatch(m, e)): self.bt_activate(i, e)
        elif e.type == "spawn": self.spawn_msg(e, m)
        elif e.type == "sbe":                                   # an encounter composite's SuicideMessage (no 0x50 taken)
            if kind == "user" and e.binding == "sco" and e.suicide and mid == e.suicide and e.obj >= 0 and self.objs[e.obj].alive:
                self.set_alive(e.obj, False); self.gdc_detach(e.obj)
                s = self.find_squad(e.squad_crc)
                if s >= 0 and self.e[s].ai and i in self.e[s].ai["alive"]: self.e[s].ai["alive"].remove(i)
                self.log("%s destroyed (SuicideMessage); its spawner takes no 0x50" % e.o["name"])
        elif e.type == "gag": self.gag_msg(i, e, m)
        elif e.type == "trig": self.trig_msg(i, e, m)
        elif e.type == "gdc": self.gdc_msg(i, e, m)
        elif e.type == "ptrig": self.ptrig_msg(e, m)
        elif e.type == "parea":
            kind, mid = m[0], m[1]
            if kind == "user" and e.deact_crc and mid == e.deact_crc: e.pa_on = 0; self.log("%s disabled" % e.o["name"])
            elif kind == "user" and e.act_crc and mid == e.act_crc: e.pa_on = 1; self.log("%s enabled" % e.o["name"])
        elif e.type == "pcomp": self.pc_msg(i, e, m)
        elif e.type == "act":
            if kind == "user" and e.cls == "WaitForUserMessage" and e.no_reset and mid == e.msg: e.received = True
        elif e.type == "etrig":
            if kind == "user": self.etrig_msg(i, e, mid)
        elif e.type == "enc": self.enc_msg(i, e, mid)
        elif e.type == "ladder" and kind == "user":            # InActiveState's EnableMessage
            if not e.active and e.enable and mid == e.enable:
                if e.inside: self.offer_(i, e)
                e.active = True; self.log("%s -> ActiveState" % e.o["name"])
        elif e.type == "cso":                                      # ActiveState: the user message Deactivate
            if kind == "user" and e.io_active and mid == crc("Deactivate"): self.io_reset(e, "Deactivate")
        elif e.type == "csot" and kind == "user":
            if e.deact_crc and mid == e.deact_crc:
                if e.inside: self.withdraw(e)
                self.csot_state(i, e, False)
            elif e.act_crc and mid == e.act_crc: self.csot_state(i, e, True)
        elif e.type == "arena":
            if kind == "group" and mid == CDELETE and arg in e.chunk: self.send_user(e.unloaded, i)
        elif e.type == "airlock":
            if kind == "group" and mid == CDELETE and (arg & 0xFFFFFFFF) == ((e.chunk[0] & 0xFFFFFFFF) | 0x80000000): self.send_user(e.unloaded, i)

    # -------- BasicTrigger
    def bt_set(self, e, a):
        if e.active != a: self.log("%s -> %s" % (e.o["name"], "ActiveState" if a else "InActiveState"))
        e.active = a
    def bt_deactivate(self, i, e):
        if not e.activatable: return
        if not e.inside and e.chk_deact:
            a = self.send_group(e.on_exit, i); b = self.send_user(e.u_exit, i)
            if (a or b) and e.oneshot: return
        self.bt_set(e, False)
    def bt_activate(self, i, e):
        if not e.activatable: return
        if e.inside and e.chk_act:
            a = self.send_group(e.on_enter, i); b = self.send_user(e.u_enter, i)
            if (a or b) and e.oneshot: return
        self.bt_set(e, True)
    def bt_activate_use(self, i, e):
        if not e.active: return
        a = self.send_group(e.on_act, i); b = self.send_user(e.u_act, i)
        if e.oneshot and (a or b): self.bt_set(e, False)
    def bt_tele(self, i, e, enter):
        if not e.active: e.inside = enter; return
        if enter: a = self.send_group(e.on_enter, i); b = self.send_user(e.u_enter, i); e.inside = True
        else: a = self.send_group(e.on_exit, i); b = self.send_user(e.u_exit, i); e.inside = False
        if e.oneshot and (a or b): self.bt_set(e, False)

    # -------- ContextSensitiveObjectTrigger
    @staticmethod
    def anim_name(a): return "PushButton" if a == 0 else "SurpriseFromBack" if 0 < a < 3 else "none"
    def offer_(self, i, e):
        self.offer = i
        self.log("%s offers the use prompt (text #%08x, %s%s)" % (e.o["name"], e.text_key, self.anim_name(e.use_anim), ", one-time" if e.onetime else ""))
    def withdraw(self, e):
        if self.offer >= 0: self.log("%s withdraws the use prompt" % e.o["name"])
        self.offer = -1
    def csot_state(self, i, e, ready):
        if e.active == ready: return
        e.active = ready
        self.log("%s -> %s" % (e.o["name"], "ReadyState" if ready else "SleepingState"))
        if ready and e.inside: self.offer_(i, e)
    def csot_tele(self, i, e, t):
        if not e.active:
            if t != "use": e.inside = t == "enter"
            return
        if t == "enter":
            e.inside = True
            if e.available: self.offer_(i, e)
            self.send_group(e.on_enter, i); self.send_user(e.u_enter, i)
        elif t == "exit":
            e.inside = False; self.withdraw(e)
            self.send_group(e.on_exit, i); self.send_user(e.u_exit, i)
        else:
            if not e.available: return
            self.send_group(e.on_act, i); self.send_user(e.u_act, i)
            if e.cs_zone >= 0: self.io_use(e.cs_zone, None)         # the zone's 0x162
            snd = self.L.i32(e.o, "ActivationSound") & 0xFFFFFFFF   # at the trigger
            if snd: self.au_play(snd)
            if e.onetime: self.csot_state(i, e, False); return
            if e.act_timer > 0:
                e.available = False; e.timer_vb = F32(e.act_timer * F32(59.94))
                self.log("%s unavailable for %.2f s" % (e.o["name"], e.act_timer))
    def csot_timer(self, i, e, vb):
        if e.timer_vb <= 0: return
        e.timer_vb = F32(e.timer_vb - F32(vb))
        if e.timer_vb > 0: return
        e.timer_vb = F32(0); e.available = True
        self.log("%s available again" % e.o["name"])
        if e.inside: self.offer_(i, e)

    # -------- ContextSensitiveObject, the death trap's zone (eagl_script.c io_*). The host has no
    # soldiers: the team counts, weights and the schedulers' 0x194 / 0x195 log nothing
    def io_use(self, zi, npc):                                     # the zone's 0x162
        z = self.e[zi]; w = "the player" if npc is None else npc
        if not z.io_active:                                        # ReadyState
            z.io_ready = False
            if z.io_rot: z.io_t = F32(z.io_rtime * F32(60.0))
            z.io_active = True
            self.log("%s: used by %s -> ActiveState" % (z.o["name"], w))
        else:                                                      # ActiveState
            if z.io_rot: z.io_t = F32(z.io_rtime * F32(60.0))
            self.log("%s: used again by %s" % (z.o["name"], w))
    def io_reset(self, z, why):
        z.io_ready, z.io_t, z.io_active = True, None, False
        self.log("%s -> ReadyState (%s)" % (z.o["name"], why))
    def io_timer(self, z, vb):
        if z.io_t is None: return
        z.io_t = F32(z.io_t - F32(vb))
        if z.io_t > 0: return
        z.io_t = None
        if z.io_active: self.io_reset(z, "reset timer")
    def io_step(self):                                             # first call: the triggers linked by CSOName
        if self.io_linked: return
        self.io_linked = True
        m = {self.e[k].name_crc: k for k in self.io_map}
        for t in self.e:
            if t.type == "csot": t.cs_zone = m.get(self.L.mcrc(t.o, "CSOName"), -1)

    # -------- LadderTrigger / ZipLineTrigger (.. /..): the record offered; use (or StartOnEnter): 0x1f7
    def lz_start(self, e): self.log("%s: 0x1f7 to the player (path %d)" % (e.o["name"], e.lz_path))
    def ladder_tele(self, i, e, t):
        if not e.active:
            if t != "use": e.inside = t == "enter"
            return
        if t == "enter": self.offer_(i, e); e.inside = True
        elif t == "exit": self.withdraw(e); e.inside = False
        else: self.lz_start(e)
    def zip_tele(self, i, e, t):
        if t == "enter":
            self.offer_(i, e); e.inside = True
            if e.lz_on_enter: self.withdraw(e); self.lz_start(e)
        elif t == "exit": self.withdraw(e); e.inside = False
        else: self.lz_start(e)

    # -------- spawner
    def spawn_create(self, e):
        if e.state != "wait" or e.count <= 0: return
        e.count -= 1; e.pending = False; e.state = "created"; e.create_at = -1
        self.set_alive(e.obj, True)
        self.log("%s created (%s)" % (e.o["name"], self.L.str(e.o, "TriggerClass")))
        self.gdc_attach(e.obj)
    def spawn_schedule(self, e):
        if e.state != "wait" or e.count <= 0 or e.create_at >= 0: return
        e.create_at = self.frame + 1
    def spawn_destroy(self, e, why):
        if e.state != "created": return
        e.state = "dead"; self.set_alive(e.obj, False)
        self.log("%s destroyed (%s)" % (e.o["name"], why))
        self.gdc_detach(e.obj)
    def spawn_rearm(self, e, why):                                   # telegram 0x50
        if e.state != "created": return
        self.set_alive(e.obj, False); self.gdc_detach(e.obj)
        e.count += 1; e.create_at = -1
        if e.count == 1: e.state = "wait"; e.cgbi = True
        else: e.state = "dead"                                         # (WaitForOpenSlotState, not ported)
        self.log("%s destroyed (%s); its spawner waits for MSGID_CreateGroupByID" % (e.o["name"], why))
    def spawn_suicide(self, e, why):
        if self.objs[e.obj].composite: self.spawn_rearm(e, why)
        else: self.spawn_destroy(e, why)
    def spawn_msg(self, e, m):
        kind, mid, sender, arg, xg = m
        if (kind == "group" and mid == 43 and e.state == "created" and e.o["cls"] == "BasicNeutralObject"
                and self.gmatch(m, e)):                                # MSGID_CommitSuicide -> 0x50
            self.log("%s: MSGID_CommitSuicide from %s" % (e.o["name"], self.e[sender].o["name"] if sender >= 0 else "(its group)"))
            self.spawn_rearm(e, "0x50 from its BasicNeutralObject"); return
        if kind == "user":
            if e.smode == 2 and mid in e.som: self.spawn_schedule(e)
            if e.state == "created":
                if e.suicide and mid == e.suicide: self.spawn_suicide(e, "SuicideMessage"); return
                self.obj_message(e.obj, mid)
            return
        if mid == DEACT and self.gmatch_ns(m, e): e.active178 = False
        if e.state == "dead":                                          # ChildDiedState: MSGID_Reset only
            if mid == RESET and self.gmatch_ns(m, e):
                e.count, e.state, e.cgbi, e.create_at = 1, "wait", True, -1
                self.log("%s: its spawner is reset (MSGID_Reset)" % e.o["name"])
            return
        if not e.cgbi or e.state != "wait": return
        if mid == CREATE and self.gmatch_ns(m, e):
            if e.active178: self.spawn_schedule(e)
            else: e.pending = True
        elif mid == ACT and self.gmatch_ns(m, e) and not e.active178:
            e.active178 = True
            if e.pending: self.spawn_create(e)

    # -------- streaming
    def st_group(self, create, c): self.broadcast("group", CCREATE if create else CDELETE, -1, c)
    def st_ready(self, i, r, c): self.ready(c, i, r)
    def request(self, req, ready, ent): self.st.request(req, ready, ent)
    def start(self):                    # LEVELSPECIFICDATA Compartment over 0 0 0 0
        r = ((self.start_cpts or []) + [0, 0, 0, 0])[:4]
        self.log("level start: chunks %d %d %d %d requested" % tuple(r))
        self.st.request(r, [-1] * 4, -1, True, True)
        self.st.finish()
    def ready(self, c, i, r):
        e = self.e[i]
        if e.type == "airlock": self.send_user(e.loaded, i); return
        if e.type != "arena": return
        if r == 1:
            self.send_user(e.first, i)
            if e.mode == 1: self.send_user(e.all, i)
        elif r == 2 and e.mode == 2: self.send_user(e.all, i)
        elif r == 3 and e.mode == 3: self.send_user(e.all, i)

    # -------- objects (eagl_obj.c)
    def hook(self, k, ev):
        if ev == "gaganim":                                        # 0x17c to the component: the animation finished
            d = self.objs[k].gag_dir
            self.log("%s gag animation done" % self.objs[k].name)
            if d in self.dirs: self.d_advance(d)
            return
        ei = self.obj_ent.get(k)
        if ei is None: return
        e = self.e[ei]
        msg = {"open": "OpeningState", "close": "ClosingState", "opened": "OpenState", "closed": "ClosedState",
               "work": "work animation starts", "workdone": "work animation done"}.get(ev)
        if msg: self.log("%s %s" % (e.o["name"], msg))
        f = {"open": "OnDoorOpen", "close": "OnDoorClose", "enter": "OnPlayerEnter", "exit": "OnPlayerExit"}.get(ev)
        if f: self.send_user(self.L.lst(e.o, f), ei)
        elif ev == "suicide": self.spawn_suicide(e, "SuicideOnWorkAnimComplete")
    def obj_event(self, k, ty, val):                       # for an object (eagl_script.c obj_event)
        ob = self.objs[k]
        if ty == 0xcaf0:                                           # the alias on the object
            self.log("%s animation sound" % ob.name); self.au_play(val)
        elif ty == 0xcb25:                                         # a user message from the owner
            self.log("%s animation message" % ob.name); self.broadcast("user", val, self.obj_ent.get(k, -1))
    def set_alive(self, k, a):
        ob = self.objs[k]
        if ob.alive == a: return
        ob.alive = a
        if not a: ob.req = None; ob.gag_anim = False; return
        ob.first, ob.inside, ob.players, ob.working, ob.state = bool(ob.ctl), False, 0, False, "Closed"
        if ob.ctl == "door": ob.locked = ob.start_locked                # +0xdc = StartLocked
    def door_enter(self, k, s):
        ob = self.objs[k]; ob.state = s
        if s == "Opening": self.hook(k, "open")
        if s == "Closing": self.hook(k, "close")
        if s == "Open": self.hook(k, "opened")
        if s == "Closed": self.hook(k, "closed")
        a = {"Closed": 1, "Open": 0, "Opening": 2, "Closing": 3}[s]
        ob.req = Request(ob.anims[a][1], ob.anims[a][0])
    def obj_message(self, k, c):
        ob = self.objs[k]
        if not ob.alive or not c: return
        if ob.ctl == "door" and not ob.first:
            if ob.state == "Open" and c == ob.lock_crc: ob.locked = True; self.door_enter(k, "Closing"); return
            if ob.state == "Closed" and c == ob.unlock_crc:
                ob.locked = False
                if ob.players: self.door_enter(k, "Opening")
                return
        if ob.ctl == "sac" and c == ob.start_crc:
            if ob.working and not ob.interruptible: return
            ob.first, ob.working = False, True
            ob.req = Request(ob.work[1], ob.work[0])
            self.hook(k, "work")
    def objects_update(self, p, dt):
        for k, ob in enumerate(self.objs):
            if not ob.alive: continue
            if ob.ctl == "door":
                inside = in_volume(self.L, ob.o, ob.vol, p) if p is not None else False
                if ob.first:
                    ob.first = False; ob.inside = inside; ob.players = 1 if inside and ob.on_player else 0
                    self.door_enter(k, "Open" if ob.start_opened else "Opening" if ob.players and not ob.locked else "Closed")
                elif inside and not ob.inside:
                    ob.inside = True; self.hook(k, "enter")
                    if ob.on_player: ob.players += 1
                    if ob.state == "Closed" and not ob.locked and ob.players: self.door_enter(k, "Opening")
                elif not inside and ob.inside:
                    ob.inside = False; self.hook(k, "exit")
                    ob.players = max(ob.players - 1, 0)
                    if ob.state == "Open" and not ob.players: self.door_enter(k, "Closing")
            elif ob.ctl == "sac" and ob.first:
                ob.first = False
                ob.req = Request(ob.work[1], ob.work[0]) if ob.work_on == 0 else Request(ob.idle[1], ob.idle[0])
            if not ob.alive: continue
            done = ob.req.update(dt) if ob.req else False
            if ob.req and ob.req.fired:
                ev, ob.req.fired = ob.req.fired, []
                for ty, val in ev: self.obj_event(k, ty, val)
            if done and ob.ctl == "door":
                if ob.state == "Opening": self.door_enter(k, "Open" if not ob.locked and ob.players else "Closing")
                elif ob.state == "Closing": self.door_enter(k, "Opening" if not ob.locked and ob.players else "Closed")
            if done and ob.gag_anim:
                ob.gag_anim = False; self.hook(k, "gaganim")
            if done and ob.ctl == "sac" and ob.working:
                ob.working = False
                self.hook(k, "workdone")
                if ob.suicide_done: self.hook(k, "suicide")

    # ================================================================== other level triggers
    PRESENT = ("CameraShakeTrigger", "BroadcastZone")
    def cvis(self, cid, vf):
        self.log("Compartment Visibility triggered: ID=%i, VF=%s" % (cid, "true" if vf else "false"))
        self.st.set_visible(cid, vf)
    def trig_init(self, e):
        L, o, c = self.L, e.o, e.o["cls"]
        if c == "Objective_Master":                                # handlers (n = 1..10: add, completed, hint)
            e.handlers = []
            for n in range(1, 11):
                for f, k in (("AddObjMsg%02d", "add"), ("CompletedObjMsg%02d", "done"), ("HintMsg%02d", "hint")):
                    h = L.mcrc(o, f % n)
                    if h: e.handlers.append((h, k, n))
        elif c == "ObjectiveSequence":                             # root: MSGID_ObjectiveSequenceNext
            e.objn, e.nprompts, e.bonus = L.i32(o, "Objectivcrcber"), L.i32(o, "NumberOfPrompts"), L.i32(o, "ObjectiveIsBonus") & 0xFF
            e.count, e.done = 0, False
            e.completed, e.u_completed = L.lst(o, "CompletedMessage"), L.lst(o, "UserCompletedMessage")
        elif c == "Waypoint":                                      # handlers
            e.lists = {0x160: L.lst(o, "OnPlayerEnter"), 0x161: L.lst(o, "OnPlayerExit"), 0x162: L.lst(o, "OnActivate")}
            e.oneshot, e.fired = L.i32(o, "OneShot") & 0xFF, False
            e.handlers = {}
            for f in ("Activate", "DrawEnable", "DrawDisable"):
                h = L.mcrc(o, f)
                if h: e.handlers[h] = f
            e.wtype, e.ph = L.i32(o, "Type"), []
        elif c == "SavePoint":
            e.enabled, e.used, e.spid = (L.i32(o, "StartEnabled") & 0xFF) != 0, False, L.i32(o, "SavePointID")
            e.en_crc, e.dis_crc = L.mcrc(o, "SavePointEnableMsg"), L.mcrc(o, "SavePointDisableMsg")
        elif c == "SwitchLevelTrigger":                            # ActiveState
            e.active, e.act_crc = True, L.mcrc(o, "ActivateMsg")
        elif c == "DirectDamageTrigger":                           # Init
            e.on_enter, e.on_exit = L.lst(o, "OnPlayerEnter"), L.lst(o, "OnPlayerExit")
            e.act_crc, e.deact_crc = L.mcrc(o, "ActivationMsg"), L.mcrc(o, "DeactivationMsg")
            e.delay, e.dot = F32(L.f32(o, "DelayBeforeActivation")), L.i32(o, "DeactivateOnTimer") & 0xFF
            e.until = F32(F32(L.f32(o, "TimeUntilDeactivation")) * F32(60.0))   # kept as a float
            e.ttype, e.pending, e.t_act, e.t_deact, e.active = L.i32(o, "TriggerType"), False, None, None, False
            e.dd_tt = L.i32(o, "TriggerType", 2)     #
            e.dd_type = L.i32(o, "DamageType", 2)
            dmg = F32(L.f32(o, "Damage", 0.0))
            e.dd_damage = F32(dmg * F32(0.25)) if e.dd_tt == 0 else dmg if e.dd_tt == 1 else F32(0)
        elif c == "VaporizeNPCTrigger":                            #: no soldiers in the host
            e.act_crc, e.vp_kill, e.vp_player = L.mcrc(o, "ActivateMessage"), L.i32(o, "KillPlayer") & 0xFF, False
        elif c == "AttachObjectTrigger":
            e.ao_tgt, e.ao_done, e.ao_h, e.ao_t = 0, False, [None] * 10, None
        elif c == "DisableMultiSpawnTrigger":
            e.squad_name, e.dis_crc = L.str(o, "SquadName"), L.mcrc(o, "DisableOnUserMessage")
        elif c == "InGameMessage":
            e.show_crc, e.hide_crc, e.text_key = L.mcrc(o, "MessageName"), L.mcrc(o, "DeActivateMessageName"), L.i32(o, "ToyboxTextKey") & 0xFFFFFFFF
            # a MessageName already defined: the object is ignored and listens to neither name
            if e.show_crc in self.igm_names: e.show_crc = e.hide_crc = 0
            self.igm_names.add(e.show_crc)
        elif c in ("PathFinderTrigger", "AmbienceTrigger"):        # 0x160, MSGID_Activate
            e.oneshot, e.fired = L.i32(o, "OneShot") & 0xFF, False
            e.on_enter, e.act_crc = (L.i32(o, "OnPlayerEnter") & 0xFF) != 0, L.mcrc(o, "ActivateMessage")
        elif c == "AsyncBankLoadTrigger": e.bank = L.i32(o, "BankID")   # 0x160
        elif c == "PlaySoundOnNPC_Trigger":                        # +0x24 = StartActive; Action, Sound, Group, OneShot
            e.enabled, e.paction = (L.i32(o, "StartActive") & 0xFF) != 0, L.i32(o, "Action")
            e.alias, e.oneshot = L.i32(o, "Sound") & 0xFFFFFFFF, L.i32(o, "OneShot") & 0xFF
        elif c == "SkyboxTrigger": e.sky = L.i32(o, "SkyboxIndex")   # 0x160
        elif c == "FogParams":
            e.fg_near, e.fg_far = F32(L.f32(o, "NearDistance")), F32(L.f32(o, "FarDistance"))
            e.fg_rgb = [F32(L.f32(o, k)) for k in ("Red", "Green", "Blue")]
            e.fg_time, e.fg_clip = F32(L.f32(o, "TransitionTime")), F32(L.f32(o, "ClipDistance"))
            e.fg_chclip = (L.i32(o, "ChangeClipDistance") & 0xFF) != 0
            e.act_crc, e.fg_state, e.fg_ton, e.fg_t = L.mcrc(o, "ActivateMessage"), "idle", False, F32(0)
        elif c == "CompartmentVisibilityTrigger":                  # UserMessageForActivate
            e.act_crc, e.cid, e.vf = L.mcrc(o, "UserMessageForActivate"), L.i32(o, "CompartmentID"), (L.i32(o, "VisibilityFlag") & 0xFF) != 0
        elif c == "WarpMovieArenaTrigger":                         # UserMessageForActivate, else +0x44
            e.act_crc, e.nav = L.mcrc(o, "UserMessageForActivate"), L.i32(o, "NavPointID")
            e.chunk = [L.i32(o, "Compartment0", -1), L.i32(o, "Compartment1", -1), L.i32(o, "Compartment2", -1)]
            e.first, e.all, e.mode = [], [], 0
        elif c == "SoundBussTrigger":                              # 0x160 (OnPlayerEnter), ActivateMessage
            e.on_enter, e.act_crc, e.buss = (L.i32(o, "OnPlayerEnter") & 0xFF) != 0, L.mcrc(o, "ActivateMessage"), L.i32(o, "BUSSCHOICE") & 0xFFFFFFFF
        elif c == "SoundDefTrigger":                               # enter, exit, user / group handlers
            e.enabled, e.fired = (L.i32(o, "StartEnabled") & 0xFF) != 0, False
            e.alias, e.snd_oneshot = L.i32(o, "MovingSound") & 0xFFFFFFFF, L.i32(o, "OneShotSound") & 0xFF
            e.ign_prox, e.persist = L.i32(o, "IgnoreProximity") & 0xFF, L.i32(o, "PersistAfterExit") & 0xFF
            e.u_enable, e.u_disable = L.mcrc(o, "UserEnable"), L.mcrc(o, "UserDisable")
            e.u_start, e.u_stop = L.mcrc(o, "UserStartSound"), L.mcrc(o, "UserStopSound")
            e.snd, e.snd_cnt = 0, 0
    # audio (snd.h): the reference has none, as the C script without an audio interface
    def au_play(self, alias):
        if not alias or alias == crc("none"): return 0
        self.log("  sound #%08x (no audio)" % alias)
        return 0
    def buss_fire(self, e):                                        # BUSSCHOICE into mix slot 1
        if e.buss: self.log("%s: mix #%08x" % (e.o["name"], e.buss))
    def pathf_fire(self, e):                                       # the player only
        L, o = self.L, e.o
        if e.fired: return
        s = ""
        if L.i32(o, "ChangeVolume") & 0xFF: s += " volume %d%% in %d ms" % (L.i32(o, "MusicPercent"), L.i32(o, "FadeMS"))
        if L.i32(o, "SendEvent") & 0xFF: s += " event %d" % L.i32(o, "EventID")
        if L.i32(o, "SetLevel") & 0xFF: s += " intensity %d" % L.i32(o, "Intensity")
        if L.i32(o, "SetLatency") & 0xFF: s += " latency %d ms" % L.i32(o, "PathfinderLatency")
        self.log("%s: music%s" % (o["name"], s or " (nothing)"))
        if e.oneshot: e.fired = True                               # -> "Done"
    def amb_fire(self, e):
        L, o = self.L, e.o
        if e.fired: return
        s = ""
        if L.i32(o, "ChangeTrack") & 0xFF: s += " track #%08x" % (L.i32(o, "AmbientTrack") & 0xFFFFFFFF)
        if L.i32(o, "ChangeVolume") & 0xFF:
            v = F32(L.i32(o, "AmbienceVolume") * F32(0.01)); v = min(max(v, 0.0), 1.0)
            s += " volume %.2f" % v
        if L.i32(o, "ChangeAz") & 0xFF: s += " at the trigger" if L.i32(o, "AmbienceAzimuth") else " centred"
        self.log("%s: ambience%s" % (o["name"], s or " (nothing)"))
        if e.oneshot: e.fired = True
    def sdef_start(self, e):                                       # MovingSound at the trigger
        if e.snd: return
        self.log("%s starts its sound" % e.o["name"])
        e.snd = self.au_play(e.alias) or 0xFFFFFFFF
    def sdef_stop(self, e):
        if not e.snd: return
        e.snd = 0
        self.log("%s stops its sound" % e.o["name"])
    # objectives: the HUD's list: 10 entries {text key, completed, bonus, shown}
    def obj_set(self, n, text, bonus, shown, done):
        if 1 <= n <= 10: self.objectives[n - 1] = dict(text=text, done=done, bonus=bonus, shown=shown)
        self.obj_max = max(self.obj_max, n)
    def obj_master_init(self, e):                                  # Init
        L, o = self.L, e.o
        for n in range(1, 11):
            self.obj_set(n, L.i32(o, "Objective%02d" % n) & 0xFFFFFFFF, False, (L.i32(o, "ShowOnStartObj%02d" % n) & 0xFF) != 0, False)
        shown = [n for n in range(1, 11) if self.objectives[n - 1]["shown"]]
        self.log("%s: objectives %s shown at the start" % (o["name"], " ".join(map(str, shown)) or "none"))
    def obj_text(self, e, f):
        return self.L.i32(e.o, f) & 0xFFFFFFFF
    def obj_master_msg(self, e, mid):
        hit = [h for h in e.handlers if h[0] == mid]
        if not hit: return
        _, k, n = hit[-1]                                          # the last registration wins
        if k == "add":                                             # shown, AddedPromptNN for 10 s
            self.objectives[n - 1]["shown"] = True
            self.log("%s: objective %d added (prompt #%08x)" % (e.o["name"], n, self.obj_text(e, "AddedPrompt%02d" % n)))
        elif k == "done":
            if self.objectives[n - 1]["done"]: return
            self.objectives[n - 1]["done"] = True
            self.log("%s: objective %d completed (prompt #%08x)" % (e.o["name"], n, self.obj_text(e, "CompletedPrompt%02d" % n)))
        else: self.log("%s: hint %d (#%08x)" % (e.o["name"], n, self.obj_text(e, "Hint%02d" % n)))
    def obj_seq_next(self, i, e):
        e.count += 1
        if e.count == 1:
            self.obj_set(e.objn, self.obj_text(e, "Prompt1"), e.bonus != 0, True, False)
        elif e.objn <= self.obj_max and 1 <= e.objn <= 10:
            self.objectives[e.objn - 1]["text"] = self.obj_text(e, "Prompt%d" % e.count)
        self.log("%s: objective %d step %d of %d" % (e.o["name"], e.objn, e.count, e.nprompts))
        if e.count == e.nprompts:
            self.send_group(e.completed, i); self.send_user(e.u_completed, i)
            e.done = True
    def ddt_state(self, e, a):
        if e.active != a: self.log("%s -> %s" % (e.o["name"], "ActiveState" if a else "InactiveState"))
        e.active = a
        if a:                                                      # ActiveState entry
            if e.dot: e.t_deact = F32(e.until)
    def ddt_deactivate(self, e):
        e.t_act, e.t_deact, e.pending = None, None, False
        self.ddt_state(e, False)
    def ddt_activate(self, e):
        if e.pending: return
        d = F32(e.delay * F32(60.0))
        if not d > 0: e.t_act = None; self.ddt_state(e, True); return
        e.t_act, e.pending = d, True
    def ddt_timer(self, e, vb):                                    # the delay, then 0x8b
        if e.t_act is not None:
            e.t_act = F32(e.t_act - F32(vb))
            if not e.t_act > 0: e.t_act, e.t_deact, e.pending = None, None, False; self.ddt_state(e, True)
        if e.t_deact is not None:
            e.t_deact = F32(e.t_deact - F32(vb))
            if not e.t_deact > 0: self.log("%s deactivation timer" % e.o["name"]); self.ddt_deactivate(e)
    # FogParams: Idle --0x160 / ActivateMessage--> Transition --FogParamsTimer ticks--> Done;
    # ChangeFog from another FogParams -> Idle; the timer acts only while Transition is current
    def fog_begin(self, i, e):
        f = self.fog
        e.fg_state = "trans"
        c = [F32(f["start"]), F32(f["end"])] + [F32(x) for x in f["rgb"]]
        t = F32(e.fg_time * F32(30.0))
        e.fg_left = F32(1.0) if float(e.fg_time) * 30.0 < 1.0 else t
        inv = F32(F32(1.0) / e.fg_left)
        tgt = [e.fg_near, e.fg_far] + e.fg_rgb
        e.fg_cur, e.fg_d = c, [F32(F32(tgt[k] - c[k]) * inv) for k in range(5)]
        self.log("%s: fog from (%.3f %.3f; %u %u %u) to (%.3f %.3f; %.3f %.3f %.3f) over %.3f ticks" % (e.o["name"],
                 c[0], c[1], f["rgb"][0], f["rgb"][1], f["rgb"][2], e.fg_near, e.fg_far, e.fg_rgb[0], e.fg_rgb[1], e.fg_rgb[2], e.fg_left))
        self.broadcast("user", crc("ChangeFog"), i)
        if e.fg_chclip: self.log("%s: far clip %.3f" % (e.o["name"], e.fg_clip))
        e.fg_t, e.fg_ton = F32(2.0), True
    def fog_tick(self, e):
        c, d = e.fg_cur, e.fg_d
        for k in range(5): c[k] = F32(c[k] + d[k])
        for k in (2, 3, 4): c[k] = F32(0) if F32(0) > c[k] else (F32(255) if c[k] > F32(255) else c[k])
        self.fog = dict(rgb=[int(c[2]), int(c[3]), int(c[4])], start=c[0], end=c[1])
        e.fg_left = F32(e.fg_left - F32(1.0))
        if F32(0) < e.fg_left: e.fg_t, e.fg_ton = F32(2.0), True; return
        e.fg_state = "done"
        f = self.fog
        self.log("%s: fog transition done (%.3f %.3f; %u %u %u)" % (e.o["name"], f["start"], f["end"], f["rgb"][0], f["rgb"][1], f["rgb"][2]))
    def fog_timer(self, e, vb):
        if not e.fg_ton: return
        e.fg_t = F32(e.fg_t - F32(vb))
        if e.fg_t > 0: return
        e.fg_ton = False
        if e.fg_state == "trans": self.fog_tick(e)
    def psnpc_fire(self, e):                                       # MSGID_PlaySoundOnNPC per Group entry (none: 0)
        for g in (e.group if e.group else [0]):
            self.log("%s sends MSGID_PlaySoundOnNPC #%08x to group %x (to NPCs: not simulated)" % (e.o["name"], e.alias, g))
        if e.oneshot: e.enabled = False
    # AttachObjectTrigger (eagl_script.c aot_*)
    def aot_parent(self):
        if self.player is None: return None
        return [1.0, 0, 0, 0, 0, 1.0, 0, 0, 0, 0, 1.0, 0, self.player[0], self.player[1], self.player[2], 1.0]
    def aot_ping(self, i, e):
        self.broadcast("group", 5, i)
    def aot_attach(self, e):
        L, o = self.L, e.o
        if not e.ao_tgt and L.i32(o, "AttachToPlayer") & 0xFF: e.ao_tgt = 1
        if e.ao_done: return
        e.ao_done = True
        M = self.obj_matrix(o)
        for k in range(10):
            if not L.i32(o, "Use%d" % (k + 1)) & 0xFF: continue
            bind = L.i32(o, "RunTimeBinding%d" % (k + 1)) & 0xFFFFFFFF
            asset = L.str(o, "AttachAsset%d" % (k + 1))
            joint = L.i32(o, "AttachPoint%d" % (k + 1)) & 0xFFFFFFFF
            if bind != crc("eBinding_Particle"): self.log("%s: slot %d: binding #%08x (not ported)" % (o["name"], k + 1, bind)); continue
            sy, life = self.part_new(o["name"], asset)
            if sy is None: continue
            sy.set_matrix(M)
            if self.player is not None: sy.orient(self.player)
            if e.ao_tgt == 1:
                sy.set_matrix([1.0, 0, 0, 0, 0, 1.0, 0, 0, 0, 0, 1.0, 0, 0, 0, 0, 1.0])
                sy.parent = self.aot_parent
                self.log("%s: slot %d attached to the player's matrix (AttachPoint #%08x: no joint on the player)" % (o["name"], k + 1, joint))
            e.ao_h[k] = sy
    def aot_detach(self, e):
        n = 0
        for k in range(10):
            sy = e.ao_h[k]
            if sy is not None:
                if sy in self.parts.used: sy.stop()
                e.ao_h[k] = None; n += 1
        e.ao_done = False
        self.log("%s: %d attached systems let go (stop emitting)" % (e.o["name"], n))
    def aot_timer(self, e, vb):
        if e.ao_t is None: return
        e.ao_t = F32(e.ao_t - F32(vb))
        if e.ao_t > 0: return
        e.ao_t = None
        self.aot_attach(e)
    def aot_tele(self, i, e, t):                                   # (0x160)
        if t != 0x160: return
        if self.L.i32(e.o, "AttachToPlayer") & 0xFF:
            e.ao_tgt, e.ao_t = 1, F32(1.0); self.log("%s: the player enters (attach in 1 v-blank)" % e.o["name"])
        elif self.L.i32(e.o, "OnPlayerEnter") & 0xFF: self.aot_ping(i, e)
    def aot_msg(self, i, e, m):
        kind, mid, sender, arg, xg = m
        if kind != "group" or mid not in (ACT, DEACT) or sender < 0: return
        sg = self.e[sender].group
        ns = lambda n: any((g >> 16) == (n >> 16) and g in sg for g in e.group)
        if not ns(0x10000) and not ns(0x60000): return
        if mid == DEACT: self.aot_detach(e)
        elif self.L.i32(e.o, "OnActivate") & 0xFF: self.aot_ping(i, e)
    def trig_tele(self, i, e, t):
        c = e.o["cls"]
        if c == "PlaySoundOnNPC_Trigger":                          # 0x160 (Action 0), 0x161 (1), 0x162 (2)
            if e.enabled and e.paction == {0x160: 0, 0x161: 1, 0x162: 2}.get(t, -1): self.psnpc_fire(e)
            return
        if c == "Waypoint":
            if e.fired: return
            if self.send_user(e.lists[t], i) and e.oneshot: e.fired = True
        elif c == "SavePoint":
            if t == 0x160 and e.enabled and not e.used: e.used = True; self.log("%s: checkpoint %d saved" % (e.o["name"], e.spid))
        elif c == "SwitchLevelTrigger":                            # fade
            if t == 0x160 and e.active: self.switch_level(e)
        elif c == "DirectDamageTrigger":                           # ActiveState's table only
            if not e.active: return
            if t == 0x160:                                         # TriggerType 1 damages once
                if e.dd_tt == 1 and self.L.i32(e.o, "DamagesPlayers") & 0xFF:
                    self.log("%s: direct damage %.2f (type %d%s) to the player" % (e.o["name"], e.dd_damage, e.dd_type, ""))
                self.send_group(e.on_enter, i)
            elif t == 0x161: self.send_group(e.on_exit, i)
        elif c == "VaporizeNPCTrigger":                            # (KillPlayer)
            if t == 0x160 and e.vp_kill: e.vp_player = True
            elif t == 0x161: e.vp_player = False
        elif c == "DisableMultiSpawnTrigger":
            if t == 0x160: self.disable_multispawn(e)
        elif c == "PathFinderTrigger":
            if t == 0x160 and e.on_enter: self.pathf_fire(e)
        elif c == "AmbienceTrigger":
            if t == 0x160 and e.on_enter: self.amb_fire(e)
        elif c == "AsyncBankLoadTrigger":
            if t == 0x160: self.log("%s: sound bank L%d.abk" % (e.o["name"], e.bank))
        elif c == "SoundBussTrigger":
            if t == 0x160 and e.on_enter: self.buss_fire(e)
        elif c == "WarpMovieArenaTrigger":
            if t == 0x160 and not e.act_crc: self.warp_fire(i, e)
        elif c == "CompartmentVisibilityTrigger":
            if t == 0x160: self.cvis(e.cid, e.vf)
        elif c == "SkyboxTrigger":                                 # the skybox's
            if t == 0x160: self.log("%s: skybox index %d" % (e.o["name"], e.sky))
        elif c == "SoundDefTrigger":
            if e.fired: return                                     # DoneState / the root: no rows
            if t == 0x160:
                if e.enabled and not e.snd: self.sdef_start(e)
                e.snd_cnt += 1
                if e.snd_oneshot: e.fired = True                   # -> DoneState
            elif t == 0x161:
                if e.ign_prox or e.persist: return
                e.snd_cnt -= 1
                if e.snd_cnt <= 0: e.snd_cnt = 0; self.sdef_stop(e)
        elif c == "FogParams":
            if t == 0x160 and e.fg_state == "idle": self.fog_begin(i, e)
        elif c == "AttachObjectTrigger": self.aot_tele(i, e, t)
        elif c == "ClearDumpObjectsTrigger":                       # (ActiveState), then InActiveState
            if t == 0x160 and not getattr(e, "cleared", False):
                e.cleared = True
                self.log("%s: every unprotected dump object deleted (0x5d800) -> InActiveState" % e.o["name"])
        elif c in self.PRESENT and t == 0x160: self.log("  (%s: not simulated)" % c)
    def navpoint(self, nid):
        for o in self.L.B.objs:
            if o["cls"] == "NavPoint" and self.L.i32(o, "ID", -1) == nid: return o
        return None
    def warp_fire(self, i, e):                                     # (the movie not played)
        L, o = self.L, e.o
        self.log("%s: movie %s skipped (fades %.2f / %.2f s not simulated)" % (o["name"], L.str(o, "MovieFilename"),
                 float(F32(L.f32(o, "FadeOutToMovie_Secs"))), float(F32(L.f32(o, "FadeInFromMovieEnd_Secs")))))
        self.request([e.chunk[0], e.chunk[1], e.chunk[2], e.chunk[2]], [1, 2, 3, 3], i)
        self.st.finish()
        np_ = self.navpoint(e.nav)
        if np_ is None: self.log("%s: no NavPoint %d" % (o["name"], e.nav)); return
        p = [float(F32(x)) for x in np_["pos"]]
        self.log("%s: player warped to %s (%.3f, %.3f, %.3f)" % (o["name"], np_["name"], p[0], p[1], p[2]))
    def switch_level(self, e):
        L, o = self.L, e.o
        e.active = False
        self.level_end = 3
        self.log("%s: the level ends, switching to mission %d level %d (save point %d)"
                 % (o["name"], L.i32(o, "SwitchToMission"), L.i32(o, "SwitchToLevel"), L.i32(o, "SavePointID")))
    def disable_multispawn(self, e):                               # the squad AI's spawn limits -> -1
        k = self.find_squad(crc(e.squad_name)) if e.squad_name else -1
        if k >= 0 and self.e[k].ai is not None:
            self.e[k].ai["life"] = self.e[k].ai["conc"] = -1
            self.log("%s: squad %s multi-spawn off" % (e.o["name"], e.squad_name))
    def trig_msg(self, i, e, m):
        kind, mid, sender, arg, xg = m
        c = e.o["cls"]
        if c == "VaporizeNPCTrigger":                              # ActivateMessage
            if kind == "user" and e.act_crc and mid == e.act_crc:
                self.log("%s vaporizes 0 soldiers%s" % (e.o["name"], " and the player" if e.vp_player else ""))
            return
        if c == "DirectDamageTrigger":                             # MSGID_Deactivate: ActiveState only
            if e.active:
                if kind == "group" and mid == DEACT:
                    if self.gmatch(m, e): self.ddt_deactivate(e)        # a sender's groups or the message's own
                elif kind == "user" and e.deact_crc and mid == e.deact_crc: self.ddt_deactivate(e)
            elif (kind == "user" and e.act_crc and mid == e.act_crc) or (kind == "group" and mid == ACT and self.gmatch(m, e)):
                self.ddt_activate(e)
            return
        if c == "ObjectiveSequence":                               # root table
            if kind == "group" and mid == OBJNEXT and sender >= 0 and self.gmatch(m, e): self.obj_seq_next(i, e)
            return
        if c == "AttachObjectTrigger": self.aot_msg(i, e, m); return
        if c == "PathFinderTrigger" and kind == "group" and mid == ACT and self.gmatch(m, e): self.pathf_fire(e); return
        if kind != "user": return
        if c == "FogParams":
            if mid == crc("ChangeFog"):
                if sender < 0 or sender == i: return
                if e.fg_state != "idle": self.log("%s: Idle (ChangeFog from %s)" % (e.o["name"], self.e[sender].o["name"]))
                e.fg_state = "idle"
            elif e.fg_state == "idle" and e.act_crc and mid == e.act_crc: self.fog_begin(i, e)
            return
        if c == "PathFinderTrigger":
            if e.act_crc and mid == e.act_crc: self.pathf_fire(e)
        elif c == "AmbienceTrigger":
            if e.act_crc and mid == e.act_crc: self.amb_fire(e)
        elif c == "SoundBussTrigger":
            if e.act_crc and mid == e.act_crc: self.buss_fire(e)
        elif c == "WarpMovieArenaTrigger":
            if e.act_crc and mid == e.act_crc: self.warp_fire(i, e)
        elif c == "CompartmentVisibilityTrigger":
            if e.act_crc and mid == e.act_crc: self.cvis(e.cid, e.vf)
        elif c == "SoundDefTrigger":
            if e.fired: return                                     # DoneState: the user handlers sit on NotYetTriggeredState
            if e.u_enable and mid == e.u_enable:
                e.enabled = True
                if e.inside and not e.snd: self.sdef_start(e)
                if e.snd_oneshot: e.fired = True
            elif e.u_disable and mid == e.u_disable: e.enabled = False; self.sdef_stop(e)
            elif e.u_start and mid == e.u_start: self.sdef_start(e)
            elif e.u_stop and mid == e.u_stop: self.sdef_stop(e)
        elif c == "Objective_Master": self.obj_master_msg(e, mid)
        elif c == "Waypoint":
            f = e.handlers.get(mid)
            if f == "Activate":
                self.log("%s is the current waypoint" % e.o["name"])
                if self.cur_wp >= 0 and self.cur_wp != i: self.wp_clear(self.e[self.cur_wp])
                self.cur_wp = i
                if e.wtype == 1 and not e.ph: self.wp_create(e)
            elif f == "DrawEnable":
                self.log("%s: waypoints drawn" % e.o["name"])
                if e.wtype == 1 and not e.ph: self.wp_create(e)
            elif f == "DrawDisable":
                self.log("%s: waypoints hidden" % e.o["name"])
                if e.wtype == 1: self.wp_clear(e)
        elif c == "SavePoint":
            if e.en_crc and mid == e.en_crc: e.enabled = True
            elif e.dis_crc and mid == e.dis_crc: e.enabled = False
        elif c == "SwitchLevelTrigger":
            if e.act_crc and mid == e.act_crc and e.active: self.switch_level(e)
        elif c == "DisableMultiSpawnTrigger":
            if e.dis_crc and mid == e.dis_crc: self.disable_multispawn(e)
        elif c == "InGameMessage":
            if e.show_crc and mid == e.show_crc: self.log("%s shows text #%08x" % (e.o["name"], e.text_key))
            elif e.hide_crc and mid == e.hide_crc: self.log("%s hidden" % e.o["name"])

    # ================================================================== particles (
    # ParticleComponent, waypoint markers); systems: tools/particle.py
    def rand_draw(self): return self.rand()
    @staticmethod
    def part_type(path):                                           # CRC of the base name, no extension
        b = re.split(r"[\\/]", path)[-1]
        if "." in b: b = b[:b.rindex(".")]
        return b, crc(b)
    def part_new(self, who, path):
        """: (system or None, its finite lifetime / -1 when infinite / None when nothing was created)"""
        if not path: return None, None
        nm, t = self.part_type(path)
        if t not in self.parts.defs and t in self.mesh_defs:          # the map's entry is a mesh definition
            pr, sl = self.mesh_defs[t]; free = self.mesh_cap - self.mesh_used
            if not ((0 < pr and -1 < free) or (-1 < pr and 2 < free)) or free <= 0:
                self.log("%s: mesh particles %s (refused by the pool)" % (who, nm)); return None, None
            self.mesh_used += 1; self.rand_draw()                         # SystemLifeVariance's draw
            sy = MeshSys(sl == 0.0)
            self.log("%s: mesh particles %s%s" % (who, nm, " (until stopped)" if sy.infinite else ""))
            return sy, -1.0                                              # 0: no timer
        if t not in self.parts.defs:
            self.log("%s: particles %s (no definition)" % (who, nm)); return None, None
        sy = self.parts.create(t)
        if sy is None: self.log("%s: particles %s (refused by the pool)" % (who, nm)); return None, None
        if sy.infinite: self.log("%s: particles %s (until stopped)" % (who, nm)); return sy, -1.0
        self.log("%s: particles %s (%.3f s)" % (who, nm, sy.d.SysLifetime)); return sy, sy.d.SysLifetime
    def obj_matrix(self, o):
        r = o["rot"]; p = o["pos"]
        return [r[0], r[1], r[2], 0, r[3], r[4], r[5], 0, r[6], r[7], r[8], 0, p[0], p[1], p[2], 1.0]
    def ptrig_one(self, e, path, M, out):
        sy, life = self.part_new(e.o["name"], path)
        if sy is None: return out
        sy.set_matrix(M)
        if self.player is not None: sy.orient(self.player)
        if sy.infinite: e.ph.append(sy)
        return life
    def ptrig_create(self, e):
        L, o = self.L, e.o
        M = [float(F32(x)) for x in self.obj_matrix(o)]
        if e.alias: self.au_play(e.alias)                          # the Sound at the trigger
        out = mx = -1.0
        if e.pmode == 0:
            out = self.ptrig_one(e, L.str(o, "Particles"), M, out); mx = max(mx, out) if out > mx else mx
        elif e.pmode == 1:
            for k in range(1, 6):
                if not L.i32(o, "UseParticle_%d" % k) & 0xFF: continue
                out = self.ptrig_one(e, L.str(o, "Particle_%d" % k), M, out)
                if out > mx: mx = out
        for si in L.lst(o, "MultipleParticles", (13, 6)):
            out = self.ptrig_one(e, L.B.strs[si] if si < len(L.B.strs) else "", M, out)
            if out > mx: mx = out
        if mx > 0.0: e.ptm.append([F32(float(F32(mx)) * float(F32(59.93999481201172))), 1])
    def ptrig_activate(self, e, re_):                              # (ReactivateMsg)
        if not re_ and e.pact: return
        e.pact = True
        d = float(F32(e.pdelay)) * 60.0
        if d > 0.0: self.log("%s activates in %.2f s" % (e.o["name"], e.pdelay)); e.ptm.append([F32(d), 0]); return
        self.log("%s activates" % e.o["name"])
        self.ptrig_create(e)
    def ptrig_deactivate(self, e, why):
        if not e.pact: e.ph = []; return
        e.pact = False
        self.log("%s deactivates (%s): %d systems stop emitting" % (e.o["name"], why, len(e.ph)))
        for sy in e.ph:
            if sy in self.parts.used: sy.stop()
        e.ph, e.ptm = [], []
    def parea_spawn(self, e, pos, who):
        if not e.pa_on: return
        M = [1.0, 0, 0, 0, 0, 1.0, 0, 0, 0, 0, 1.0, 0, pos[0], pos[1], pos[2], 1.0]; made = 0
        for si in self.L.lst(e.o, "Particles", (13, 6)):
            nm, t = self.part_type(self.L.B.strs[si] if si < len(self.L.B.strs) else "")
            if t not in self.parts.defs: continue
            sy = self.parts.create(t)
            if sy is None: continue
            sy.set_matrix(M)
            if sy.infinite: self.log("%s: infinite particles %s refused" % (e.o["name"], nm)); sy.kill(); continue
            made += 1
        if e.alias and e.alias != crc("none"): self.au_play(e.alias)
        self.log("%s: %s enters at (%.2f %.2f %.2f): %d systems" % (e.o["name"], who, pos[0], pos[1], pos[2], made))
    def ptrig_msg(self, e, m):
        kind, mid, sender, arg, xg = m
        if kind == "group":
            if mid == ACT and self.gmatch(m, e): self.ptrig_activate(e, False)
            elif mid == DEACT and self.gmatch(m, e): self.ptrig_deactivate(e, "MSGID_Deactivate")
            return
        if e.react_crc and mid == e.react_crc: self.ptrig_activate(e, True)
        elif e.deact_crc and mid == e.deact_crc: self.ptrig_deactivate(e, "DeactivateMsg")
        elif e.act_crc and mid == e.act_crc: self.ptrig_activate(e, False)
    def ptrig_timer(self, e, vb):
        i = 0
        while i < len(e.ptm):
            e.ptm[i][0] = F32(e.ptm[i][0] - F32(vb))
            if e.ptm[i][0] > 0: i += 1; continue
            kind = e.ptm.pop(i)[1]
            if kind == 0: self.ptrig_create(e)                     # ParticleTriggerTimer
            else: self.ptrig_deactivate(e, "lifetime over"); i = 0  # 0x8a
    # -------- particle components
    def pc_attach(self, k):
        ct = self.L.str(self.objs[k].o, "ChildType")
        if not ct: return
        for i, c in enumerate(self.e):
            if c.type != "pcomp" or self.L.str(c.o, "ObjectDefBinding") != ct: continue
            p = Ent(); p.ent, p.obj, p.ph = i, k, []
            self.pinst.append(p)
            if c.soi: self.pc_start(p)                             # StartOnInitialize
    def pc_start(self, p):
        c = self.e[p.ent]; who = "%s on %s" % (c.o["name"], self.objs[p.obj].name)
        joint = self.L.str(c.o, "AttachJoint")
        if not self.has_joint(p.obj, joint): self.log("%s: no joint '%s'" % (who, joint))
        for si in self.L.lst(c.o, "Particle", (13, 6)):
            sy, life = self.part_new(who, self.L.B.strs[si] if si < len(self.L.B.strs) else "")
            if sy is not None and sy.infinite: p.ph.append(sy)
    def has_joint(self, k, joint):
        if not joint: return False
        ob = self.objs[k]
        if not hasattr(ob, "joints"):
            ob.joints = set()
            ent = objects.library(self.L.lfc).get(zlib.crc32(re.split(r"[\\/]", self.crp_of(ob.o))[-1][:-4].encode())) if self.crp_of(ob.o) else None
            sk = ent[1].get("Skeleton") if ent else None
            if sk in self.L.files: ob.joints = {n for n, M, par in objects.skeleton(self.L.files[sk])}
        return joint in ob.joints
    def crp_of(self, o, depth=0):
        s = self.L.str(o, "ChildType")
        if not s or depth > 3: return None
        if s.lower().endswith(".crp"): return s
        for d in self.L.B.objs:
            if d["name"] == s: return self.crp_of(d, depth + 1)
        return None
    def pc_stop(self, p, why):
        if p.ph: self.log("%s on %s: %d systems removed (%s)" % (self.e[p.ent].o["name"], self.objs[p.obj].name, len(p.ph), why))
        for sy in p.ph: self.parts.release(sy)
        p.ph = []
    def pc_detach(self, k):
        for p in [p for p in self.pinst if p.obj == k]:
            self.pc_stop(p, "the object is destroyed"); self.pinst.remove(p)
    def pc_msg(self, i, e, m):
        kind, mid, sender, arg, xg = m
        if kind != "user": return
        for p in [p for p in self.pinst if p.ent == i]:
            if e.stop_crc and mid == e.stop_crc: self.pc_stop(p, "StopMessage")
            elif not e.soi and e.start_crc and mid == e.start_crc: self.pc_start(p)
    # -------- the current waypoint's markers
    def wp_clear(self, e):
        if not e.ph: return
        self.log("%s: %d marker systems stop emitting" % (e.o["name"], len(e.ph)))
        for sy in e.ph:
            if sy in self.parts.used: sy.stop()
        e.ph = []
    def wp_create(self, e):
        if self.owp < 0: return
        M = [float(F32(x)) for x in self.obj_matrix(e.o)]
        for si in self.L.lst(self.e[self.owp].o, "Particles", (13, 6)):
            sy, life = self.part_new(e.o["name"], self.L.B.strs[si] if si < len(self.L.B.strs) else "")
            if sy is not None and sy.infinite: e.ph.append(sy); sy.set_matrix(M)

    # ================================================================== scripted gags (
    # GagTrigger, GagDirectorComponent)
    # A gag = the Action_* instances sharing a GagName, keyed by ActionIndex (the last one wins).
    # A director runs one: Run executes the action at an index, Advance the next one;
    # no action at the index ends the gag. Directors: one per GagTrigger (owner: the trigger), one per
    # GagDirectorComponent on each object whose definition it binds to (owner: the component).
    def act_init(self, e):
        L, o = self.L, e.o
        e.cls = o["cls"][7:]
        e.gname, e.index = crc(L.str(o, "GagName")), L.i32(o, "ActionIndex")
        c = e.cls
        if c in ("SendUserMessage", "Message"): e.msgs = L.lst(o, "Messages")
        if c == "Wait": e.secs = F32(L.f32(o, "Seconds"))
        if c == "PlaySound": e.alias, e.wait = L.i32(o, "alias") & 0xFFFFFFFF, L.i32(o, "WaitForSoundEnd") & 0xFF
        if c == "PlayAnimation": e.anim, e.wait = L.str(o, "anim"), L.i32(o, "WaitForAnimEnd") & 0xFF
        if c == "WaitForUserMessage":
            e.msg, e.no_reset, e.received = L.mcrc(o, "Message"), L.i32(o, "DoesNotReset") & 0xFF, False
        if c == "Label": e.label = L.str(o, "LabelName")
        if c == "BranchOnVar":
            e.var, e.value = L.str(o, "VariableName"), (L.i32(o, "VariableDefaultsToTrue") & 0xFF) != 0
            e.gag_to, e.label_to = L.str(o, "GagScriptToBranchTo"), L.str(o, "LabelToBranchTo")
        if c == "SetBranchVariable":
            e.gag_to, e.var, e.value = L.str(o, "GagScript"), L.str(o, "VariableName"), (L.i32(o, "SetVariableToTrue") & 0xFF) != 0
        if c == "GotoScriptedGag": e.gag_to = L.str(o, "GagScript")
        if c == "EndTheLevel": e.victory = L.i32(o, "Victory") & 0xFF
        if c == "WaitForHelpCardButtonPress": e.key = L.i32(o, "PAUSE_HotKeys")
    def gags_build(self):
        for i, e in enumerate(self.e):
            if e.type == "act": self.gags.setdefault(e.gname, {})[e.index] = i
        self.ent_of_inst = {e.inst: i for i, e in enumerate(self.e)}
    def act_at(self, g, k):
        i = self.gags.get(g, {}).get(k)
        return None if i is None else self.e[i]
    def gag_init(self, e):                                         # Init
        L, o = self.L, e.o
        e.script, e.mine = L.str(o, "GagScript"), L.i32(o, "RunGagOnMyself") & 0xFF
        e.wfm, e.wfum = L.i32(o, "WaitForMessageInstead") & 0xFF, L.i32(o, "WaitForUserMessageInstead") & 0xFF
        e.action, e.oneshot, e.ignore = L.i32(o, "Action"), L.i32(o, "OneShot") & 0xFF, L.i32(o, "IgnoreActivationWhileActive") & 0xFF
        e.msgid, e.umsg = L.i32(o, "Message") & 0xFFFF, L.mcrc(o, "UserMessage")
        e.state, e.running = "WaitForMessageState" if e.wfm or e.wfum else "NotYetTriggeredState", False
        d = Ent(); d.kind, d.owner, d.obj, d.gag, d.idx, d.wait = "T", len(self.e), -1, None, -1, 0
        e.dir = d; self.dirs.append(d)
    def gag_state(self, e, st):
        if e.state != st: self.log("%s -> %s" % (e.o["name"], st))
        e.state = st
    def gag_tele(self, i, e, t):                                   # (0x15e / 0x15f: NPCs)
        if e.state not in ("NotYetTriggeredState", "AlreadyTriggeredState"): return
        if e.action != {0x160: 2, 0x161: 3, 0x162: 4}[t]: return
        self.gag_run(i, e)
        self.gag_state(e, "DoneState" if e.oneshot else "AlreadyTriggeredState")
    def gag_msg(self, i, e, m):
        kind, mid, sender, arg, xg = m
        d = e.dir
        if kind == "user" and d.wait and mid == d.wait: self.d_advance(d); return
        if e.state != "WaitForMessageState": return
        if (kind == "user" and e.wfum and e.umsg and mid == e.umsg) or \
           (kind == "group" and e.wfm and mid == e.msgid and self.gmatch(m, e)):
            self.gag_run(i, e)
            self.gag_state(e, "DoneState" if e.oneshot else "AlreadyTriggeredState")
    def gag_run(self, i, e):
        if e.ignore and e.running: return
        e.running = True
        if e.mine:
            self.log("Starting Gag '%s' activated by player 0" % e.script)
            self.d_start(e.dir, e.script)
        else: self.log("%s sends MSGID_StartScriptedGag '%s' (to NPCs: not simulated)" % (e.o["name"], e.script))
    def gdc_init(self, e):
        L, o = self.L, e.o
        e.script, e.on, e.smsg = L.str(o, "GagDirectorScript"), L.i32(o, "StartGagOn"), L.mcrc(o, "StartMessage")
    def gdc_attach(self, k):                                       # the object is created: its components
        self.pc_attach(k)
        for ci in self.objs[k].gdcs:
            i = self.ent_of_inst.get(ci)
            if i is None: continue
            c = self.e[i]
            d = Ent(); d.kind, d.owner, d.obj, d.gag, d.idx, d.wait = "C", i, k, None, -1, 0
            self.dirs.append(d)
            if c.on == 0:
                self.log("%s on %s runs gag '%s'" % (c.o["name"], self.objs[k].name, c.script)); self.d_goto(d, c.script)
    def gdc_detach(self, k):
        self.pc_detach(k)
        gone = [d for d in self.dirs if d.kind == "C" and d.obj == k]
        self.dirs = [d for d in self.dirs if d not in gone]
        self.gag_timers = [t for t in self.gag_timers if t[1] not in gone]
    def gdc_msg(self, i, e, m):
        kind, mid, sender, arg, xg = m
        if kind != "user": return
        for d in [d for d in self.dirs if d.kind == "C" and d.owner == i]:
            if d not in self.dirs: continue
            if d.wait and mid == d.wait: self.d_advance(d)
            elif e.on == 1 and e.smsg and mid == e.smsg:
                self.log("%s on %s runs gag '%s'" % (e.o["name"], self.objs[d.obj].name, e.script)); self.d_goto(d, e.script)
    def gag_timers_update(self, vb):                               # the Wait telegrams
        out = []
        for t in list(self.gag_timers):
            t[0] = F32(t[0] - F32(vb))
            if not t[0] > 0: self.gag_timers.remove(t); out.append(t)
        for t in out:
            if t[1] in self.dirs: self.d_advance(t[1])
    # -------- director
    def d_name(self, d): return self.e[d.owner].o["name"]
    def d_start(self, d, name):
        self.log("Running gag %s ..." % name)
        self.d_goto(d, name)
    def d_goto(self, d, name, k=0):
        g = crc(name)
        if g not in self.gags: self.log("%s: no gag '%s'" % (self.d_name(d), name)); self.d_end(d); return
        self.d_run(d, g, k)
    def d_run(self, d, g, k):
        if d.gag is not None:
            a = self.act_at(d.gag, d.idx)
            if a is not None: self.act_exit(d, a)
        d.gag, d.idx = g, k
        a = self.act_at(g, k)
        if a is not None: self.act_exec(d, a)
        else: self.d_end(d)
    def d_advance(self, d):
        if d.gag is None: return
        a = self.act_at(d.gag, d.idx)
        if a is not None: self.act_exit(d, a)
        d.idx += 1
        a = self.act_at(d.gag, d.idx)
        if a is None: self.d_end(d)
        else: self.act_exec(d, a)
    def d_end(self, d):
        if d.kind == "C":                                          # nothing but a debug line
            self.log("%s gag '%s' ends" % (self.d_name(d), self.L.cname(d.gag) if d.gag is not None else "-")); return
        e = self.e[d.owner]
        if d.gag is not None:
            a = self.act_at(d.gag, d.idx)
            if a is not None: self.act_exit(d, a)
            self.log("%s gag '%s' ends" % (e.o["name"], self.L.cname(d.gag)))
        d.gag, d.idx, e.running = None, -1, False
        self.gag_state(e, "DoneState" if e.oneshot else "WaitForMessageState" if e.wfm or e.wfum else "NotYetTriggeredState")
    def d_branch(self, d, gname, label):
        if not gname:
            k = self.label_index(d.gag, label)
            if k < 0: self.log("%s: no label '%s'" % (self.d_name(d), label)); return
            d.idx = k; self.d_advance(d)
        else:
            g = crc(gname); k = self.label_index(g, label)
            if k < 0: self.log("%s: no label '%s' in gag '%s'" % (self.d_name(d), label, gname)); return
            self.log("Running gag %s ..." % gname)
            self.d_run(d, g, k)
    def label_index(self, g, label):                               # index 0, 1, 2 ... up to the first gap
        k = 0
        while True:
            a = self.act_at(g, k)
            if a is None: return -1
            if a.cls == "Label" and a.label == label: return k
            k += 1
    def act_exit(self, d, a):                                      # the waits unregister (director +0x5c)
        if a.cls in ("WaitForUserMessage", "WaitForMessage", "WaitForHelpCardButtonPress"): d.wait = 0
    SIMPLE = ("CameraShake", "VibratController", "ScreenFlash", "SetInterruptibleFlag", "ChangeCollision", "SetGravity",
              "HideWeapon", "SetCanForceAim", "SetCanBePushed", "SetHeadTrackPlayer", "SetPlayerInvincibility",
              "SetPlayerAvatarVisible", "SetTutorialFlag", "SetPlayerControlType", "SetPlayerInvertFlag", "MotionBlur",
              "Label", "CameraFOV", "Letterbox", "Fade", "SetRagdoll", "GotoAIState", "AttachPlayer", "DetachPlayer",
              "SetLocationTarget", "StartMotionPlayback", "EnablePlayerWeapon", "DisablePlayerWeapon",
              "DisableCurrentPlayerWeapon", "CompartmentVisibility", "AttachToCompositeObject")
    def act_exec(self, d, a):
        c = a.cls
        self.log("%s gag '%s' #%d %s" % (self.d_name(d), self.L.cname(d.gag), d.idx, c))
        if c in self.SIMPLE:                                       # presentation / player / NPC state: logged
            if c == "CompartmentVisibility": self.cvis(self.L.i32(a.o, "CompartmentID"), (self.L.i32(a.o, "VisibilityFlag") & 0xFF) != 0)
            self.d_advance(d)
        elif c == "SendUserMessage":
            for m in a.msgs: self.broadcast("user", m, d.owner)
            self.d_advance(d)
        elif c == "Message":                                       # to each group, no sender
            for m in a.msgs:
                for g in a.group: self.broadcast("group", m & 0xFFFF, -1, xg=g, frm=self.d_name(d))
            self.d_advance(d)
        elif c == "Wait":                                          # 0x221 ->: Seconds x 60 v-blanks
            t = F32(a.secs * F32(60.0))
            if t > 0: self.gag_timers.append([t, d])
            else: self.d_advance(d)
        elif c == "PlaySound":                                     # alias "none" plays nothing
            if a.alias == crc("none"):
                if a.wait: self.log("  (alias none: waits for nothing, stalls)")
                else: self.d_advance(d)
                return
            self.au_play(a.alias)                                  # no audio: not played -> message 199 at once
            self.d_advance(d)
        elif c == "PlayAnimation":                                 # the owner's animation (+0x58)
            if d.kind == "T" or d.obj < 0: self.d_advance(d); return   # a trigger has none
            ob = self.objs[d.obj]
            have, steps = aso_steps(self.L, a.anim)
            ob.req = Request(steps, have); ob.gag_anim, ob.gag_dir = bool(a.wait), d
            self.log("  %s plays %s%s" % (ob.name, a.anim.rsplit(":", 1)[-1], " (waits)" if a.wait else ""))
            if not a.wait: self.d_advance(d)
        elif c == "WaitForUserMessage":
            if a.no_reset and a.received: self.d_advance(d)
            else: d.wait = a.msg; self.log("  waits for '%s'" % self.L.cname(a.msg))
        elif c == "WaitForHelpCardButtonPress":                    # the user message of the action's name
            nm = ACTION_NAME[a.key] if 0 <= a.key < 20 else "?"
            d.wait = crc(nm if 0 <= a.key < 20 else ""); self.log("  waits for help-card button %d ('%s')" % (a.key, nm))
        elif c == "Return": self.d_end(d)
        elif c == "GotoScriptedGag": self.d_goto(d, a.gag_to)
        elif c == "BranchOnVar":
            if a.value: self.d_branch(d, a.gag_to, a.label_to)
            else: self.d_advance(d)
        elif c == "SetBranchVariable":                             # the first BranchOnVar of that name
            g = crc(a.gag_to) if a.gag_to else d.gag
            for k in sorted(self.gags.get(g, {})):
                b = self.act_at(g, k)
                if b.cls == "BranchOnVar" and b.var == a.var: b.value = a.value; break
            self.d_advance(d)
        elif c == "EndTheLevel":
            self.level_end = a.victory; self.log("  the level ends (%s)" % ("victory" if a.victory else "failure"))
        elif c == "Vanish" and d.kind == "C":                      # the GDC's
            if self.objs[d.obj].composite:
                self.log("  %s vanishes (0x93960 -> 0x97410)" % self.objs[d.obj].name)
                ei = self.obj_ent.get(d.obj)
                if ei is not None and self.e[ei].type == "spawn": self.spawn_rearm(self.e[ei], "Action_Vanish")
                elif self.objs[d.obj].alive:
                    self.set_alive(d.obj, False); self.gdc_detach(d.obj)
                    self.log("%s destroyed (Action_Vanish)" % self.objs[d.obj].name)
            else: self.log("  (Vanish on a non-composite host: not traced)")
        elif c in ("Vanish", "RunToPoint", "RunToPointDirect", "WaitForMessage", "WaitForPlayer"):
            self.log("  (an NPC action: waits for the NPC, not simulated)")
        else:
            self.log("  (not implemented)"); self.d_advance(d)

    # ================================================================== encounters
    # Encounter flags (+0x574): 1 frozen, 2 active, 4 ended, 8 started
    ACTIONS = {0: "start", 1: "freeze", 2: "end", 3: "reset", 4: "spawn squad"}
    def enc_init(self, e):                                         # handlers
        L, o = self.L, e.o
        e.name = L.str(o, "EncounterName"); e.name_crc = crc(e.name) if e.name else 0
        e.flags, e.squads, e.gb, e.vars, e.listeners = 0, [], None, {}, {}
        e.gbpath = L.str(o, "GEARBox"); e.aware = L.i32(o, "StartAwareOfPlayer") & 0xFF; e.team = L.i32(o, "Team")
        e.handlers = {}                                            # dynamic handler map: id -> kind, last wins
        c = L.mcrc(o, "CreateOnUserMessage")
        if c: e.handlers[c] = "create"
        c = L.mcrc(o, "DestroyOnUserMessage")
        if c: e.handlers[c] = "destroy"
    def etrig_init(self, e):
        L, o = self.L, e.o
        e.enc_crc, e.squad_crc, e.squad_name = L.mcrc(o, "EncounterName"), L.mcrc(o, "Squad"), L.str(o, "Squad")
        e.cond, e.action, e.oneshot = L.i32(o, "Condition"), L.i32(o, "Action"), L.i32(o, "OneShot") & 0xFF
        e.enabled, e.fired = (L.i32(o, "StartEnabled") & 0xFF) != 0, False
        e.handlers = {}
        for f, k in (("ActivateMessage", "activate"), ("EnableMessage", "enable"), ("DisableMessage", "disable")):
            c = L.mcrc(o, f)
            if c: e.handlers[c] = k
    def squad_init(self, e):                                       # SquadDef; squad AI
        L, o = self.L, e.o
        e.name = L.str(o, "SquadName"); e.name_crc = crc(e.name) if e.name else 0
        e.members, e.spawn_req, e.has_members, e.ai, e.enc = [], False, False, None, -1
        e.multi = L.i32(o, "IsMultiSpawn") & 0xFF
        e.max_life, e.max_conc = (L.i32(o, "MaxLifetimeSpawns"), L.i32(o, "MaxConcurrentSpawns")) if e.multi else (-1, -1)
    def sbe_init(self, e):                                         # StartByEncounter spawner
        L, o = self.L, e.o
        e.squad_crc, e.state, e.spawn_pos, e.npc = L.mcrc(o, "Squad"), "NotYetCreated", None, False
        b = L.i32(o, "eRuntimeBinding") & 0xFFFFFFFF
        e.binding = "npc" if b == crc("eBinding_NPC") else "sco" if b == crc("SkeletalCompositeObject") else "other"
        e.suicide = L.mcrc(o, "SuicideMessage") if e.binding == "sco" else 0   # the composite's own
    def find_squad(self, c):
        for i, e in enumerate(self.e):
            if e.type == "squad" and c and e.name_crc == c: return i
        return -1
    def find_enc(self, c):
        for i, e in enumerate(self.e):
            if e.type == "enc" and c and e.name_crc == c: return i
        return -1
    def enc_squads(self, i, e):                                    # 0x4e
        for k in range(1, 11):
            n = self.L.str(e.o, "Squad%d" % k)
            if not n: continue
            s = self.find_squad(crc(n))
            if s < 0: self.log("Can't find squad %s from encounter %s" % (n, e.name)); continue
            e.squads.append((s, self.L.i32(e.o, "Squad%dSpawn" % k)))
            self.e[s].enc = i
    def sbe_join(self, i, e):                                      # 0x4e
        s = self.find_squad(e.squad_crc)
        if s >= 0: self.e[s].members.append(i)

    # -------- EncounterTrigger
    def etrig_fire(self, i, e):
        if e.fired and e.oneshot: return
        if not e.enabled: return
        e.fired = True
        k = self.find_enc(e.enc_crc)
        what = self.ACTIONS.get(e.action, "action %d" % e.action)
        if e.action == 4: what += " " + e.squad_name
        self.log("%s fires: %s %s" % (e.o["name"], what, self.e[k].name if k >= 0 else "(no encounter)"))
        if k < 0: return
        enc = self.e[k]
        if e.action == 0: self.enc_start(k, enc)
        elif e.action == 1: self.enc_freeze(k, enc)
        elif e.action == 2: self.enc_kill(k, enc, False)
        elif e.action == 3: self.enc_reset(k, enc)
        elif e.action == 4 and enc.flags & 2:
            s = self.find_squad(e.squad_crc)
            if s >= 0: self.squad_spawn(self.e[s])
    def etrig_tele(self, i, e, t):
        if t == "enter": e.inside = True
        elif t == "exit": e.inside = False
        if (t == "enter" and e.cond == 0) or (t == "exit" and e.cond == 1) or (t == "use" and e.cond == 2): self.etrig_fire(i, e)
    def etrig_msg(self, i, e, mid):
        k = e.handlers.get(mid)
        if k == "activate":
            if e.cond == 3: self.etrig_fire(i, e)
        elif k == "enable": e.enabled = True
        elif k == "disable": e.enabled = False

    # -------- Encounter
    def enc_start(self, k, e):
        f = e.flags
        if f & 2 or f & 4: return
        e.flags = f | 10
        self.log("%s starts" % e.name)
        self.gear_load(k, e)
        if e.aware: self.log("%s: squads start aware of the player" % e.name)
        for s, mode in e.squads:
            if mode == 1: self.squad_spawn(self.e[s])
        if not e.flags & 1 and e.gb: self.gear_eval(k, e, 1)       # OnInit
        e.flags &= ~1
    def enc_freeze(self, k, e):
        if e.flags & 1 or e.flags & 4: return
        self.log("%s freezes" % e.name)
        for s, mode in e.squads: self.squad_msg(self.e[s], "Freeze")
        e.flags = (e.flags & ~2) | 1
    def enc_kill(self, k, e, force):
        if not (force or (e.flags & 8 and not e.flags & 4)): return
        self.log("%s ends" % e.name)
        for s, mode in e.squads: self.squad_kill(self.e[s])
        e.handlers = {}
        if e.gb:
            self.gear_eval(k, e, 4)                                # OnDestroy
            e.gb = None
        e.flags = (e.flags & ~2) | 4
    def enc_reset(self, k, e):
        if e.flags & 4: return
        self.log("%s resets" % e.name)
        for s, mode in e.squads: self.squad_msg(self.e[s], "Reset")
        e.flags = (e.flags & ~1) | 2
    def enc_msg(self, k, e, mid):
        h = e.handlers.get(mid)
        if h == "create": self.enc_start(k, e)
        elif h == "destroy": self.enc_kill(k, e, False)
        elif h == "gear": self.gear_message(k, e, mid)

    # -------- squads
    def squad_spawn(self, sq):
        sq.spawn_req = True
    def squad_ai(self, sq):
        if sq.ai is None: sq.ai = dict(life=sq.max_life, conc=sq.max_conc, spawned=0, alive=[])
        return sq.ai
    def squad_msg(self, sq, m):                                    # Freeze / Reset
        for i in sq.members: self.sbe_msg(i, self.e[i], m)
    def squad_kill(self, sq):
        for i in sq.members: self.sbe_msg(i, self.e[i], "Kill")
        if sq.ai is not None and not sq.ai["alive"]: sq.ai = None
    def squad_alive(self, sq):                                     # (no damage yet: every member counts)
        return len(sq.ai["alive"]) if sq.ai else 0
    def squad_total(self, sq):
        if not sq.ai: return 0
        return sq.ai["spawned"] if sq.ai["conc"] == -1 else sq.ai["conc"]
    def squads_update(self):                                       # squads in name-CRC order
        for i in sorted((i for i, e in enumerate(self.e) if e.type == "squad"), key=lambda i: self.e[i].name_crc):
            sq = self.e[i]
            if not sq.spawn_req: continue
            ai = self.squad_ai(sq)
            self.log("squad %s spawns" % sq.name)
            for m in sq.members:
                if ai["life"] != -1 and ai["conc"] <= ai["spawned"]: break
                self.sbe_msg(m, self.e[m], "Spawn")
                ai["spawned"] += 1
            sq.spawn_req = False

    # -------- StartByEncounter spawner states NotYetCreated / Alive / Dead
    def sbe_state(self, i, e, st):
        e.state = st
        if st == "Alive" and not self.sbe_create(i, e): e.state = "NotYetCreated"
    def sbe_create(self, i, e):
        if e.binding == "npc":
            if self.npc_count >= self.npc_max:
                self.log("%s not created: %d soldiers exist" % (e.o["name"], self.npc_count)); return False
            self.npc_count += 1; e.npc = True
            s = self.find_squad(e.squad_crc)
            team = -1
            if s >= 0:
                sq = self.e[s]; self.squad_ai(sq)["alive"].append(i); sq.has_members = True
                if sq.enc >= 0: team = self.e[sq.enc].team
            p = e.spawn_pos
            self.log("%s created at (%.3f, %.3f, %.3f), team %d (%d soldiers)" % (e.o["name"], p[0], p[1], p[2], team, self.npc_count))
            return True
        if e.binding == "sco":                                     # 1.0 v-blank timer, then 0x92
            self.sco_timers.append([i, F32(1.0)]); return True
        return False
    def sbe_remove(self, i, e, why):                               # 0x239 to the object
        if e.npc:
            e.npc = False; self.npc_count -= 1
            s = self.find_squad(e.squad_crc)
            if s >= 0 and self.e[s].ai and i in self.e[s].ai["alive"]: self.e[s].ai["alive"].remove(i)
            self.log("%s removed (%s, %d soldiers)" % (e.o["name"], why, self.npc_count))
        elif e.binding == "sco":
            self.sco_timers = [t for t in self.sco_timers if t[0] != i]
            if e.obj >= 0 and self.objs[e.obj].alive: self.set_alive(e.obj, False); self.log("%s removed (%s)" % (e.o["name"], why))
    def sbe_msg(self, i, e, m):
        if e.state == "NotYetCreated":
            if m == "Spawn":
                e.spawn_pos = tuple(e.o["pos"]); self.sbe_state(i, e, "Alive")
        elif e.state == "Alive":
            if m == "Kill": self.sbe_remove(i, e, "Kill"); e.state = "Dead"
            elif m == "Freeze": self.sbe_remove(i, e, "Freeze"); e.state = "NotYetCreated"
        elif e.state == "Dead":
            if m == "Reset": self.sbe_state(i, e, "Alive")
            elif m == "ResetForRespawn": e.state = "NotYetCreated"

    # ================================================================== GEARS
    def gear_load(self, k, e):
        if e.gb is not None or not e.gbpath: return
        if e.gbpath not in self.gboxes: self.gboxes[e.gbpath] = self.gear_read(e.gbpath)
        gb = self.gboxes[e.gbpath]
        if gb is None: self.log("%s: GEARBox %s not found" % (e.name, e.gbpath)); return
        e.gb, e.bits, e.listeners = gb, set(range(gb["nrules"])), {}
        self.log("%s runs GEAR %s (%d rules)" % (e.name, gb["file"], gb["nrules"]))
        for kind in ("CConditionOnMessage", "CConditionOnUserMessage"):     # per rule group head
            for pname, nodes in gb["groups"]:
                self.gear_listen(e, gb, nodes[0], gb["objs"].get(pname), kind)
    def gear_listen(self, e, gb, node, ob, kind):
        if ob is None: return
        if ob["cls"] == kind:
            mid = ob["msgid"]
            e.handlers[mid] = "gear"
            l = e.listeners.setdefault(mid, [])
            if not any(c is ob for n, c in l): l.append((node, ob))
        if ob["cls"].startswith("CLogicOp"):
            for n in ob["ops"]: self.gear_listen(e, gb, node, gb["objs"].get(n), kind)
    def gear_read(self, path):
        fn = re.split(r"[\\/]", path)[-1].lower()
        d = next((self.L.files[n] for n in self.L.files if n.lower() == fn), None)
        if d is None: return None
        objs = {}
        info = None
        for cls, f in gear.parse(d):
            if cls == "GearboxInfo": info = f; continue
            name = f.get("ObjectName", (0, ""))[1]
            ob = dict(cls=cls, name=name, f=f, latch=False)
            op = f.get("Operator", (0, ""))[1]
            ob["op"] = {"=": 0, "!=": 1, "<": 2, "<=": 3, ">": 4, ">=": 5}.get(op, -1)
            ob["negate"] = op != "INSIDE"
            if cls == "CResult":
                ob["preds"] = [f["Predicate%d" % j][1] for j in range(f.get("NumPredicates", (0, 0))[1])]
                ob["acts"] = [f["Action%d" % j][1] for j in range(f.get("NumActions", (0, 0))[1])]
                ob["dof"], ob["dofe"] = f.get("DisableOnFire", (1, 0))[1], f.get("DisableOnlyForExecutor", (1, 0))[1]
            if cls.startswith("CLogicOp"): ob["ops"] = [f["Operand%d" % j][1] for j in range(f.get("NumOperands", (0, 0))[1])]
            if cls in ("CConditionOnMessage", "CConditionOnUserMessage"):
                a = gear.arg(f, "MessageID")
                v = a[-1][2] if a else 0
                ob["msgid"] = crc(v) if cls == "CConditionOnUserMessage" else v & 0xFFFFFFFF
            objs[name] = ob
        # the rule table: results in name order, a node per predicate, grouped by predicate name
        groups, n = {}, 0
        for rname in sorted(objs, key=lambda s: s.encode("latin-1")):
            r = objs[rname]
            if r["cls"] != "CResult": continue
            for p in r["preds"]:
                groups.setdefault(p, []).append(dict(pred=p, res=rname, idx=n)); n += 1
        gname = info.get("Name", (0, ""))[1] if info else ""
        return dict(file=re.split(r"[\\/]", path)[-1], name=gname, objs=objs, nrules=n, bits=set(range(n)), flags=0,
                    groups=sorted(groups.items(), key=lambda kv: kv[0].encode("latin-1")))
    def gear_eval(self, k, e, flag=0):
        gb = e.gb
        gb["flags"] |= flag
        for pname, nodes in gb["groups"]:
            if not e.gb: break
            h = nodes[0]["idx"]
            if h in gb["bits"] and h in e.bits:
                for node in nodes:
                    if not e.gb: break
                    self.gear_try(k, e, node)
        gb["flags"] &= ~flag
    def gear_try(self, k, e, node):
        gb = e.gb
        gb["flags"] &= ~8
        if self.gear_cond(k, e, gb["objs"].get(node["pred"])) and not gb["flags"] & 8: self.gear_fire(k, e, node)
    def gear_message(self, k, e, mid):
        if not e.gb: return
        for node, ob in list(e.listeners.get(mid, [])):
            if not e.gb: break
            ob["latch"] = True
            gb = e.gb
            if node["idx"] in gb["bits"] and node["idx"] in e.bits: self.gear_try(k, e, node)
    def gear_fire(self, k, e, node):
        gb = e.gb
        r = gb["objs"][node["res"]]
        self.log("%s GEAR: '%s' -> '%s'" % (e.name, node["pred"], r["name"]))
        for a in r["acts"]:
            ob = gb["objs"].get(a)
            if ob is not None: self.gear_action(k, e, ob)
            if e.gb is None: return
        if r["dof"]: (e.bits if r["dofe"] else gb["bits"]).discard(node["idx"])
    def abort(self, e): e.gb["flags"] |= 8
    # argument expressions: a literal, or data sources applied to the following chunks
    def gval(self, k, e, ch):
        if not ch: return None
        lit, t, v = ch[0]
        if lit: return v
        if v == "CDataSourceGameVarInt" or v == "CDataSourceGameVarString":     # the encounter's variables
            name = self.gval(k, e, ch[1:])
            want = "int" if v.endswith("Int") else "str"
            if name in e.vars and e.vars[name][0] == want: return e.vars[name][1]
            self.log("%s GEAR: no variable %s" % (e.name, name)); self.abort(e)
            return -1 if want == "int" else ""
        if v == "CDataSourceNumGuysInSquad":
            s = self.find_squad(crc(str(self.gval(k, e, ch[1:]))))
            if s < 0: self.abort(e); return 0
            return self.squad_alive(self.e[s])
        self.log("%s GEAR: data source %s not supported" % (e.name, v)); self.abort(e)
        return 0
    def garg(self, k, e, ob, p): return self.gval(k, e, gear.arg(ob["f"], p))
    def glit(self, ob, p):
        a = gear.arg(ob["f"], p); return len(a) == 1 and a[0][0]
    @staticmethod
    def cmp(op, a, b):
        return [a == b, a != b, a < b, a <= b, a > b, a >= b][op] if 0 <= op < 6 else False
    def gear_cond(self, k, e, ob):
        if ob is None: return False
        c = ob["cls"]
        if c.startswith("CLogicOp"):                               # (short-circuit)
            if not ob["ops"]: self.log("%s GEAR: '%s' has no operands" % (e.name, ob["name"])); return False
            ops = [e.gb["objs"].get(n) for n in ob["ops"]]
            if c == "CLogicOpAnd": return all(self.gear_cond(k, e, x) for x in ops)
            if c == "CLogicOpOr": return any(self.gear_cond(k, e, x) for x in ops)
            if c in ("CLogicOpNot", "CLogicOpNor"): return not any(self.gear_cond(k, e, x) for x in ops)
            if c == "CLogicOpNand": return not all(self.gear_cond(k, e, x) for x in ops)
        if c == "CConditionAlwaysTrue": return True
        if c == "CConditionOnInit": return bool(e.gb["flags"] & 1)
        if c == "CConditionOnDestroy": return bool(e.gb["flags"] & 4)
        if c in ("CConditionOnMessage", "CConditionOnUserMessage"):
            v = ob["latch"]; ob["latch"] = False; return v
        if c == "CConditionValueCompareInt":
            a = self.garg(k, e, ob, "Arg0"); b = self.garg(k, e, ob, "Arg1")
            return self.cmp(ob["op"], a, b)
        if c in ("CConditionTestNumInSquad", "CConditionTestSquadHealth", "CConditionTestSquadShields"):
            name = str(self.garg(k, e, ob, "SquadName"))
            s = self.find_squad(crc(name))
            if s < 0:
                self.log("%s GEAR: no squad %s" % (e.name, name))
                if self.glit(ob, "SquadName"): self.abort(e); return False
                return True
            sq = self.e[s]
            if not sq.has_members: self.abort(e)
            if c == "CConditionTestNumInSquad": return self.cmp(ob["op"], self.squad_alive(sq), self.garg(k, e, ob, "NumGuysInSquad"))
            p = "HealthPercentage" if c.endswith("Health") else "ShieldPercentage"
            return self.cmp(ob["op"], F32(100.0), F32(self.garg(k, e, ob, p)))   # no damage yet: 100 %
        if c == "CConditionTestEncounterHealth":
            name = str(self.garg(k, e, ob, "EncounterName"))
            j = self.find_enc(crc(name))
            if j < 0:
                if self.glit(ob, "EncounterName"): self.abort(e); return False
                return True
            x = self.e[j]
            if not (x.flags & 2) or x.flags & 4: self.abort(e); return False
            sqs = [self.e[s] for s, m in x.squads if self.e[s].has_members]
            if not any(self.squad_total(sq) for sq in sqs): self.abort(e)
            alive, tot = sum(self.squad_alive(sq) for sq in sqs), sum(self.squad_total(sq) for sq in sqs)
            h = F32(alive / tot * 100.0) if tot else F32(100.0)
            return self.cmp(ob["op"], h, F32(self.garg(k, e, ob, "PercentageLeft")))
        if c == "CConditionTestTimerState":
            t = self.timer_find(crc(str(self.garg(k, e, ob, "TimerName"))))
            if t is None: self.abort(e); left = F32(0.0)
            else: left = t["left"]
            return self.cmp(ob["op"], left, F32(self.garg(k, e, ob, "TestTime")))
        if c == "CConditionPlayerIsInTriggerVolume":
            name = str(self.garg(k, e, ob, "TriggerName"))
            t = next((x for x in self.e if x.type == "plt" and x.name_crc == crc(name)), None)
            if t is None: self.log("%s GEAR: no trigger %s" % (e.name, name)); return False
            pn = self.garg(k, e, ob, "PlayerNum")
            if pn < 0 or pn > 3: return False
            return t.inside != ob["negate"]
        self.log("%s GEAR: condition %s not supported" % (e.name, c))
        return False
    def gear_action(self, k, e, ob):
        c, n = ob["cls"], ob["name"]
        if c == "CSpawnSquadAction":
            name = str(self.garg(k, e, ob, "SquadName")); s = self.find_squad(crc(name))
            if s < 0: self.log("%s GEAR: no squad %s" % (e.name, name)); return
            self.log("%s GEAR: spawn %s" % (e.name, name)); self.squad_spawn(self.e[s])
        elif c in ("CCreateEncounterAction", "CDestroyEncounterAction"):
            name = str(self.garg(k, e, ob, "EncounterName")); j = self.find_enc(crc(name))
            if j < 0: self.log("%s GEAR: no encounter %s" % (e.name, name)); return
            if c == "CCreateEncounterAction": self.enc_start(j, self.e[j])
            else: self.enc_kill(j, self.e[j], False)
        elif c in ("CActionSetVariableInt", "CActionSetVariableString"):
            d = str(self.garg(k, e, ob, "Dest")); v = self.garg(k, e, ob, "Source")
            e.vars[d] = ("int" if c.endswith("Int") else "str", v)
            self.log("%s GEAR: %s = %s" % (e.name, d, v))
        elif c == "CActionIntMath":
            d = str(self.garg(k, e, ob, "Dest")); op = self.garg(k, e, ob, "Operator")
            a = self.garg(k, e, ob, "Arg0"); b = self.garg(k, e, ob, "Arg1")
            op, a, b = (0 if x is None else x for x in (op, a, b))   # an empty data source reads 0 (an empty Operator: add)
            if op == 0: v = b + a
            elif op == 1: v = a - b
            elif op == 2: v = b * a
            elif op == 3: v = 0 if b == 0 else int(a / b)
            else: v = 0
            v = ((v + 0x80000000) & 0xFFFFFFFF) - 0x80000000
            e.vars[d] = ("int", v); self.log("%s GEAR: %s = %d" % (e.name, d, v))
        elif c == "CActionGenerateRandomInt":
            d = str(self.garg(k, e, ob, "Dest")); hi = self.garg(k, e, ob, "Max"); lo = self.garg(k, e, ob, "Min")
            r = self.rand() & 0x7FFFFFFF
            v = lo + ((r * (hi - lo + 1)) >> 31)
            v = ((v + 0x80000000) & 0xFFFFFFFF) - 0x80000000
            e.vars[d] = ("int", v); self.log("%s GEAR: %s = %d (random %d..%d)" % (e.name, d, v, lo, hi))
        elif c == "CActionEnableRule":
            gb = e.gb
            if gear.arg(ob["f"], "GearBoxName"):
                g = str(self.garg(k, e, ob, "GearBoxName"))
                if g != "<not set>":
                    gb = next((x for x in self.gboxes.values() if x and x["name"] == g), None)
                    if gb is None: self.log("%s GEAR: no GearBox %s" % (e.name, g)); return
            rule = str(self.garg(k, e, ob, "RuleName")); en = self.garg(k, e, ob, "Enable"); ex = self.garg(k, e, ob, "ExecutorOnly")
            grp = next((nodes for p, nodes in gb["groups"] if p == rule), None)
            if grp is None: self.log("%s GEAR: no rule %s" % (e.name, rule)); return
            bits = e.bits if ex else gb["bits"]
            if en: bits.add(grp[0]["idx"])
            else: bits.discard(grp[0]["idx"])
            self.log("%s GEAR: rule '%s' %s" % (e.name, rule, "enabled" if en else "disabled"))
        elif c == "CCreateTimerAction":
            msg = self.garg(k, e, ob, "MessageToPost"); name = str(self.garg(k, e, ob, "TimerName"))
            t = F32(self.garg(k, e, ob, "TimeoutTime"))
            if not self.free_timers: self.log("%s GEAR: no free timer" % e.name); return
            slot = self.free_timers.pop(0)
            self.timer_slots[slot] = dict(slot=slot, name=name, crc=crc(name), left=t, msg=msg)
            self.timers.append(self.timer_slots[slot])
            self.log("%s GEAR: timer %s %.1f" % (e.name, name, t))
        elif c == "CResetTimerAction":
            t = self.timer_find(crc(str(self.garg(k, e, ob, "TimerName"))))
            if t is None: self.log("%s GEAR: no timer" % e.name); return
            t["left"] = F32(self.garg(k, e, ob, "TimeoutTime"))
        elif c == "CSendUserMessageAction":
            self.broadcast("user", crc(str(self.garg(k, e, ob, "MessageID"))), k)
        elif c == "CSendMessageAction":
            self.garg(k, e, ob, "MessageGroup"); self.broadcast("group", self.garg(k, e, ob, "MessageID") & 0xFFFFFFFF, -1)
        elif c == "CActionDisplayDebugMessage":
            self.log("%s GEAR debug: %s" % (e.name, self.garg(k, e, ob, "MessageText")))
        elif c == "CPlaySoundFromSquadAction":                     # SoundName, then SquadName
            snd = str(self.garg(k, e, ob, "SoundName")); name = str(self.garg(k, e, ob, "SquadName"))
            s = self.find_squad(crc(name))
            if s < 0: self.log("%s GEAR: Failed to find squad '%s'" % (e.name, name)); return
            sq = self.e[s]
            if self.squad_alive(sq) < 1: self.log("%s GEAR: Squad %s has no members from which to play a sound!" % (e.name, name)); return
            self.log("%s GEAR: %s plays %s" % (e.name, self.e[sq.ai["alive"][0]].o["name"], snd))
        else:                                                      # AI movement and squad sounds
            self.log("%s GEAR: %s '%s' (not simulated)" % (e.name, c, n))
    def timer_find(self, c):
        return next((t for t in self.timers if t["crc"] == c), None)
    def timers_update(self, vb):                                   # then
        out = []
        for t in list(self.timers):
            t["left"] = F32(t["left"] - F32(vb))
            if not t["left"] > 0: self.timers.remove(t); out.append(t)
        for t in out:
            self.free_timers.append(t["slot"])
            self.log("timer %s expired" % t["name"])
            if t["msg"]: self.broadcast("group", t["msg"] & 0xFFFFFFFF, -1)
        exp = []
        for t in self.sco_timers:
            t[1] = F32(t[1] - F32(vb))
            if not t[1] > 0: exp.append(t)
        for t in exp:
            self.sco_timers.remove(t)
            i = t[0]; e = self.e[i]
            if e.obj >= 0: self.set_alive(e.obj, True)
            self.log("%s created (StartByEncounter)" % e.o["name"])
    def rand(self):
        A, B, C, D, E, F = self.rng; M = 0xFFFFFFFF
        u1 = (E + F) & M; c = 1 if (u1 < F or u1 < E) else 0
        u2 = (u1 + c + D) & M; c = 1 if u2 < D else 0
        u3 = (u2 + c + C) & M; c = 1 if u3 < C else 0
        u4 = (u3 + c + B) & M; c = 1 if u4 < B else 0
        A = (A + u4 + c) & M; F = (F + 1) & M
        E, D, C, B = u1, u2, u3, u4
        if F == 0:
            E = (E + 1) & M
            if E == 0:
                D = (D + 1) & M
                if D == 0:
                    C = (C + 1) & M
                    if C == 0:
                        B = (B + 1) & M
                        if B == 0: A = (A + 1) & M
        self.rng = [A, B, C, D, E, F]
        return A
    def ai_update(self):                                           # encounters in name-CRC order
        for k in sorted((i for i, e in enumerate(self.e) if e.type == "enc"), key=lambda i: self.e[i].name_crc):
            e = self.e[k]
            if e.gb and not e.flags & 1: self.gear_eval(k, e)
        self.io_step()

    # -------- one step
    def step(self, frame, p, dt, use=0):
        self.frame = frame
        vb = int(F32(dt) * F32(59.94) + F32(0.5))
        self.player = [float(F32(x)) for x in p] if p is not None else None
        for e in self.e:
            if e.type == "spawn" and e.create_at >= 0 and e.create_at <= frame: self.spawn_create(e)
        self.st.update()
        for i, e in enumerate(self.e):
            if e.type == "csot": self.csot_timer(i, e, vb)
            elif e.type == "cso": self.io_timer(e, vb)
            elif e.type == "trig" and e.o["cls"] == "DirectDamageTrigger": self.ddt_timer(e, vb)
            elif e.type == "ptrig": self.ptrig_timer(e, vb)
            elif e.type == "trig" and e.o["cls"] == "FogParams": self.fog_timer(e, vb)
            elif e.type == "trig" and e.o["cls"] == "AttachObjectTrigger": self.aot_timer(e, vb)
        self.gag_timers_update(vb)
        self.timers_update(vb)
        if use and p is not None:
            if self.offer >= 0:
                self.log("player uses %s (%s)" % (self.e[self.offer].o["name"], self.anim_name(self.e[self.offer].use_anim))); self.offer = -1
            else: self.log("player presses use")
            for i, e in enumerate(self.e):
                if not e.vol or not e.inside: continue
                if e.type == "basic": self.bt_activate_use(i, e)
                elif e.type == "csot": self.csot_tele(i, e, "use")
                elif e.type == "etrig": self.etrig_tele(i, e, "use")
                elif e.type == "gag": self.gag_tele(i, e, 0x162)
                elif e.type == "trig": self.trig_tele(i, e, 0x162)
                elif e.type == "ladder": self.ladder_tele(i, e, "use")
                elif e.type == "zip": self.zip_tele(i, e, "use")
                elif e.type == "cso": self.io_use(i, None)          # the zone itself takes 0x162
        for i, e in enumerate(self.e):
            if not e.vol: continue
            inside = in_volume(self.L, e.o, e.vol, p) if p is not None else False
            if inside == e.inside: continue
            if e.type == "basic":
                self.log("player %s %s" % ("enters" if inside else "leaves", e.o["name"])); self.bt_tele(i, e, inside)
            elif e.type == "csot":
                self.log("player %s %s" % ("enters" if inside else "leaves", e.o["name"])); self.csot_tele(i, e, "enter" if inside else "exit")
            elif e.type == "etrig":
                self.log("player %s %s" % ("enters" if inside else "leaves", e.o["name"])); self.etrig_tele(i, e, "enter" if inside else "exit")
            elif e.type == "plt":
                self.log("player %s %s" % ("enters" if inside else "leaves", e.o["name"])); e.inside = inside
            elif e.type == "parea":                                 # 0x160
                e.inside = inside
                if inside and e.pa_player: self.parea_spawn(e, p, "the player")
            elif e.type == "gag":
                self.log("player %s %s" % ("enters" if inside else "leaves", e.o["name"])); e.inside = inside
                self.gag_tele(i, e, 0x160 if inside else 0x161)
            elif e.type == "trig":
                self.log("player %s %s" % ("enters" if inside else "leaves", e.o["name"])); e.inside = inside
                self.trig_tele(i, e, 0x160 if inside else 0x161)
            elif e.type == "cso": e.inside = inside                 # root 0x160 / 0x161: the team counts
            elif e.type in ("ladder", "zip"):
                self.log("player %s %s" % ("enters" if inside else "leaves", e.o["name"]))
                (self.ladder_tele if e.type == "ladder" else self.zip_tele)(i, e, "enter" if inside else "exit")
            else:
                e.inside = inside
                if inside: self.log("player enters %s" % e.o["name"])
                if inside and e.type == "arena":
                    c = e.chunk; self.request([c[0], c[1], c[2], c[2]], [1, 2, 3, 3], i)
                if inside and e.type == "airlock":
                    c = (e.chunk[0] | 0x80000000) - (1 << 32)
                    self.request([c] * 4, [4] * 4, i)
        self.ai_update()
        self.squads_update()
        self.parts.update(float(vb)); self.parts.advance(float(vb))   # the systems (world update), then the clock
        self.objects_update(p, dt)

def main():
    L = Level(sys.argv[1])
    S = Script(L)
    S.start()
    if len(sys.argv) < 3:
        for line in S.out: print(line)
        for e in S.e:
            if e.type == "spawn": print("  spawner %-36s %-18s %s" % (e.o["name"], L.str(e.o, "TriggerClass"), e.state))
        return
    steps = []
    for line in open(sys.argv[2], encoding="latin-1"):
        if line.startswith("st "):
            w = line.split()
            steps.append((int(w[1]), int(w[2]), (float(w[3]), float(w[4]), float(w[5])), float(w[6]), int(w[7]) if len(w) > 7 else 0))
    for f, has, p, dt, use in steps:
        # dt as the Vita computes it: v-blank steps / 59.94 in float32
        vb = round(dt * 59.94)
        S.step(f, p if has else None, F32(F32(vb) / F32(59.94)), use)
    for line in S.out: print(line)

if __name__ == "__main__":
    main()
