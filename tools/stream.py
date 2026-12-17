"""Compartment streaming: the request manager and the loader, as
port/src/world/eagl_stream.c runs them without a host (every file read takes one step; eagl_stream_finish waits)."""

MAXQ, MAXRES = 5, 64
(S_SLOT, S_AIRLOCK, S_AIRLOCK_FREE, S_ARENA, S_ARENA_FREE, S_POOL_FREE, S_CPT) = range(7)
S_CPT_WAIT, S_RTC, S_RTC_WAIT, S_BUILD, S_CDB, S_CDB_WAIT, S_DONE, S_CANCEL_IO, S_CANCEL = 9, 11, 14, 16, 17, 20, 22, 23, 24

def cname(c):
    return "%d (airlock)" % (c & 0x7FFFFFFF) if c < 0 else "%d" % c

def viv_info(entries):
    """entries: {name: bytes} of comp.viv -> (airarenaID.log text, compartment count)"""
    info, n = "", 0
    for nm, d in entries.items():
        if "_Art_c" in nm and nm.endswith(".cpt"):
            k = int("".join(ch for ch in nm.split("_Art_c")[1].split(".")[0] if ch.isdigit()) or 0); n = max(n, k + 1)
        if nm.endswith("_P_airarenaID.log"): info = d.decode("latin-1")
    return info, n

class Req:
    def __init__(self, c, sender, ready, state):
        self.chunk, self.sender, self.ready, self.state = c, sender, ready, state
        self.cancelled = self.reclaim = self.slot = self.built = self.has_target = self.reading = self.waited = False
        self.target, self.due = 0, 0
        self.vis = 1                       # +0x24 (1)

class Stream:
    def __init__(self, info, nchunks, group, ready, log):
        self.airlock = bool(info) and not info.startswith("Not")
        self.slots, self.slots_used = min(nchunks, 4), 0
        self.res = []                      # [chunk, deleted, on]
        self.q = []
        self.saved = [-1, -1, -1, -1]
        self.step = 0
        self.group, self.ready_cb, self.log = group, ready, log

    def resident(self, c): return any(r[0] == c for r in self.res)
    def set_visible(self, cid, vis):                               # else
        for c in (cid, (cid & 0xFFFFFFFF | 0x80000000) - (1 << 32)):
            for r in self.res:
                if r[0] == c: r[2] = 1 if vis else 0; return
        for r in self.q:
            if (r.chunk & 0xFFFFFFFF | 0x80000000) == (cid & 0xFFFFFFFF | 0x80000000): r.vis = 1 if vis else 0; return
    def queued(self, c): return any(r.chunk == c and not r.cancelled for r in self.q)
    def destroy(self, c):
        other = next((x for x in self.res if x[0] != c and (x[0] & 0x7FFFFFFF) == (c & 0x7FFFFFFF)), None)
        if other is not None: self.log("chunk %s freed (its compartment stays: resident as %s)" % (cname(c), cname(other[0])))
        else: self.log("chunk %s freed" % cname(c))
    def io_read(self, r):
        r.due = self.step + 1; r.reading = True; return 0
    def io_done(self, r, wait):
        if not r.reading: return True
        d = wait or self.step >= r.due
        if d: r.reading = False
        return d

    def cancel_now(self, i):
        r = self.q[i]
        self.log(("chunk %s: cancelled request removed" if r.cancelled else "chunk %s: request cancelled immediately") % cname(r.chunk))
        if r.reading: self.io_done(r, True)
        if r.slot:
            if r.built: self.destroy(r.chunk)
            if not self.airlock and self.slots_used > 0: self.slots_used -= 1
        del self.q[i]
    def cancel_later(self, r):
        if r.cancelled: self.log("chunk %s: request already cancelled" % cname(r.chunk)); return
        r.cancelled = True
        r.state = S_CANCEL_IO if r.reading else S_CANCEL
        self.log("chunk %s: request cancelled" % cname(r.chunk))
    def enqueue(self, c, sender, ready):
        if len(self.q) == MAXQ:
            for i, r in enumerate(self.q):
                if r.cancelled: self.cancel_now(i); break
        if len(self.q) == MAXQ: self.log("chunk %s: request list full, dropped" % cname(c)); return
        self.q.append(Req(c, sender, ready, S_SLOT if not self.airlock else S_ARENA if c >= 0 else S_AIRLOCK))
    def mark_deleted(self, i):
        self.res[i][1] = 1
        self.log("chunk %s marked deleted" % cname(self.res[i][0]))
        self.group(False, self.res[i][0])

    def request(self, req, ready, sender, reset=False, force=False):
        if not self.airlock:
            i = 0
            while i < len(self.q):
                r = self.q[i]
                if not r.cancelled and r.chunk not in req:
                    if len(self.q) < MAXQ: self.cancel_later(r)
                    else: self.cancel_now(i); continue
                i += 1
            for i in range(len(self.res)):
                if self.q and self.q[0].has_target and self.q[0].target == self.res[i][0]: continue
                if self.res[i][0] not in req: self.mark_deleted(i)
                else: self.res[i][1] = 0
            for k in range(4):
                if self.resident(req[k]): self.group(True, req[k]); continue
                if self.queued(req[k]):
                    if force: self.group(True, req[k])
                    continue
                self.enqueue(req[k], sender, ready[k]); self.group(True, req[k])
            return
        neg = any(c < 0 for c in req)
        if all(self.resident(c) for c in req): return
        if not neg:
            k = 0
            if not force:
                while k < 4 and self.saved[k] == req[k]: k += 1
                if k == 4: return
            for j in range(k, 4): self.saved[j] = req[j]
            i = 0
            while i < len(self.q):
                r = self.q[i]
                if r.chunk >= 0 and not r.cancelled:
                    if len(self.q) < MAXQ: self.cancel_later(r)
                    else: self.cancel_now(i); continue
                i += 1
            for i in range(len(self.res)):
                if self.res[i][0] >= 0: self.mark_deleted(i)
            for j in range(4):
                if self.queued(req[j]):
                    if force: self.group(True, req[j])
                    continue
                self.enqueue(req[j], sender, ready[j]); self.group(True, req[j])
            return
        c = req[0]; found = False
        for r in list(self.q):
            if r.chunk == c:
                if not r.cancelled: found = True
            elif r.chunk < 0: self.cancel_later(r)
        if found or self.resident(c):
            if force: self.group(True, c)
            return
        for i in range(len(self.res)):
            if self.res[i][0] < 0: self.mark_deleted(i)
        self.enqueue(c, sender, ready[0]); self.group(True, c)

    def run(self, wait):
        while True:
            if not self.q: return
            r = self.q[0]; s = r.state
            if s == S_SLOT:
                if self.slots_used >= self.slots:
                    t = next((i for i, x in enumerate(self.res) if x[1]), -1)
                    if t < 0:
                        if not r.waited: self.log("** Waiting for a compartment slot! **"); r.waited = True
                        return
                    r.target, r.has_target, r.slot, r.reclaim = self.res[t][0], True, True, True
                    self.res[t][2] = 0; r.state = S_POOL_FREE
                    return
                self.slots_used += 1; r.slot = True; r.state = S_POOL_FREE; continue
            if s == S_AIRLOCK:
                r.state = S_AIRLOCK_FREE
                anyl, all_del, off = False, True, False
                for x in self.res:
                    if x[0] >= 0: continue
                    anyl = True
                    if not x[1]: all_del = False
                    else: r.reclaim = True; x[2] = 0; off = True
                if anyl and not all_del:
                    if not r.waited: self.log("** Waiting for an airlock slot! **"); r.waited = True
                    r.state = S_AIRLOCK
                    return
                if off: return
                continue
            if s == S_AIRLOCK_FREE:
                if r.reclaim:
                    i = 0
                    while i < len(self.res):
                        if self.res[i][0] < 0: c = self.res.pop(i)[0]; self.destroy(c); continue
                        i += 1
                r.state = S_CPT; r.slot = True; continue
            if s == S_ARENA: r.state = S_ARENA_FREE; r.reclaim = True; continue
            if s == S_ARENA_FREE:
                if r.reclaim:
                    i = 0
                    while i < len(self.res):
                        if self.res[i][0] >= 0 and self.res[i][1]: c = self.res.pop(i)[0]; self.destroy(c); continue
                        i += 1
                r.state = S_CPT; r.slot = True; continue
            if s == S_POOL_FREE:
                if r.reclaim and r.has_target:
                    for i, x in enumerate(self.res):
                        if x[0] == r.target: self.res.pop(i); self.destroy(r.target); break
                    r.has_target = False
                r.state = S_CPT; continue
            if s == S_CPT:
                # GERA (eagl_stream.c S_CPT): the same file resident under the other ID (arena chunk / airlock): shared
                fk = r.chunk & 0x7FFFFFFF
                other = next((x for x in self.res if x[0] != r.chunk and (x[0] & 0x7FFFFFFF) == fk), None)
                if other is not None:
                    if len(self.res) < MAXRES: self.res.append([r.chunk, 0, r.vis])
                    self.q.pop(0)
                    self.log("chunk %s loaded (its compartment is resident as %s: shared)" % (cname(r.chunk), cname(other[0])))
                    if r.sender >= 0 and r.ready != -1: self.ready_cb(r.sender, r.ready, r.chunk)
                    return
                self.io_read(r); r.state = S_CPT_WAIT; return
            if s == S_CPT_WAIT:
                if not self.io_done(r, wait): return
                r.state = S_RTC; continue
            if s == S_RTC: self.io_read(r); r.state = S_RTC_WAIT; return
            if s == S_RTC_WAIT:
                if not self.io_done(r, wait): return
                r.state = S_BUILD; continue
            if s == S_BUILD: r.built = True; r.state = S_CDB; continue
            if s == S_CDB: self.io_read(r); r.state = S_CDB_WAIT; return
            if s == S_CDB_WAIT:
                if not self.io_done(r, wait): return
                r.state = S_DONE; continue
            if s == S_DONE:
                if len(self.res) < MAXRES: self.res.append([r.chunk, 0, r.vis])
                self.q.pop(0)
                self.log("chunk %s loaded" % cname(r.chunk))
                if r.sender >= 0 and r.ready != -1: self.ready_cb(r.sender, r.ready, r.chunk)
                return
            if s == S_CANCEL_IO:
                if not self.io_done(r, wait): return
                r.state = S_CANCEL; continue
            if s == S_CANCEL:
                if r.slot:
                    if r.built: self.destroy(r.chunk)
                    if not self.airlock and self.slots_used > 0: self.slots_used -= 1
                self.q.pop(0)
                self.log("chunk %s: cancelled request dropped" % cname(r.chunk))
                return
            return

    def update(self):
        self.step += 1
        if self.q: self.run(False)
    def finish(self):
        guard = 0
        while self.q and guard < 10000:
            self.step += 1; self.run(True); guard += 1
        if self.q: self.log("streaming did not finish (%d requests left)" % len(self.q))
    def describe(self):
        return "".join((" a%d" % (c & 0x7FFFFFFF) if c < 0 else " %d" % c) + ("(deleted)" if d else "") for c, d, _ in self.res)
