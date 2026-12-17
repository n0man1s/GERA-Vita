/* ------------------------------------------------------------------ the multiplayer avatar in single player
 * (GERA addition; experimental: compiled in only with THIRDPERSON_EXPERIMENT, a CMake option off by default).
 * The original makes the avatar only in game types 4 / 5 (a 0x310-byte object, node, bound and
 * kept at player +0x108). Its two body characters (+0x2f0 / +0x2f4; the current one +0x2ec) are CAvatarBody objects
 * (the animation-object factory's type 1) of MPProperties' MPSkin<n> type (n = the player slot's +0x2c: never written
 * outside the multiplayer front end, so 0 here: goldeneye_mp). The campaign
 * levels carry none of its data, so GERA reads it from one multiplayer map (AV_MAP: the cheapest one to load):
 * the body type (ANIMOBJECT, its skeleton, meshes, textures, .col), the 36 MultiplayerAvatar*.aso and that map's
 * anim.bnk.
 *
 * What is ported: the node update (the weapon sync, the speed / turn / direction from the
 * player node's last two placements, the locomotion state machine and its plays, the smoothing, the animation rate,
 * the body updates), the node's second pass (the bodies placed at the player node), the respawn, the
 * spawn placement, the death, the hit reaction, the actions (fire, reloads, the
 * punches, the grenade throws), the left trigger's grenade throw (the controller's), the animation
 * messages and the bodies' completion handler, the graph variables (the avatar's map), the
 * corpse fade, the bodies' animation component (base track + the four masked layers). The player-side callers are the
 * ones GERA ports (fpv_*, the spawn, DeadState).
 *
 * Kept as single player (the original collision and gameplay): the bodies' hit boxes take no bullets
 * (the player's proxy and boxes stay as they were), the completion telegrams are not forwarded to the player
 * the animation events' sounds / drops / ragdolls are logged only, no multiplayer death camera
 * the guns on JO_object_R / L without the gun logics' (see av_weapons), no power-ups, team
 * icons or network paths. Drawn in the player's own view (the original hides it there: with the node's +0x7d =
 * the owner's viewport), by the debug menu's "MP Avatar" setting. */
#define AV_MAP "2/2_46"
enum { AV_OFF, AV_BODY, AV_FULL }; /* the debug menu's draw modes */
typedef struct {
    VmTrack *t;
    float w;
    int on, comp, comp_pend;
    char entry[64];
} AvLayer;
typedef struct {
    int shown;  /* (the render node) */
    int st;     /* +0xe90: 0 none, 1 move, 2 idle, 3 turn, 4 dead */
    float rate; /* +0xfc: the animation component's rate (+0xe0 + 0x1c; the original scales its dt) */
    int e98;    /* +0xe98: 2 shown, 0 fading out, 1 faded and hidden */
    struct {
        int mode;
        float t, dur, frac;
    } fade;      /* +0xa84 (..: as the soldiers') */
    float M[16]; /* the body's world: the player node's */
    EaglJointPose *pose, *ltmp;
    float (*Wm)[16], (*S)[16];
    SkinInst inst[2]; /* the LOD1 body and head (LOD 1 with two players or fewer) */
    /* the base track (+0x2b0 listener, +0x2b4 completion) */
    VmTrack *cur;
    int comp, comp_pend;
    char ref[96];
    /* the masked layers in the component map's order: [0] (slot 3, the legs),
     * [1] (slot 2, the rest), [2] (slot 4, the left arm),
     * [3] (slot 5, the right arm) */
    AvLayer lay[4];
    EaglIrrSampler irr;
    /* the attach slots JO_object_R [0] / JO_object_L [1]
     * (+0x780 slot +0x7d8 used); L = the gun logic's local +0x30 */
    struct {
        int on;
        const PW *w;
        int joint;
        float L[16];
    } gun[2];
} AvBody;
typedef struct {
    float off_z, dist0, speed0, decel, rot, view_z, dodge_z, coll_decel, far_thr, far_speed, far_max;
} AvDcTune;
static struct {
    int on, ct, logged;
    uint8_t *bankbuf;
    EaglAnimBank bank;
    int have_bank;
    uint8_t *mask[4]; /* per joint, the layers' masks */
    /* +0x2f0 / +0x2f4, +0x2ec */
    AvBody body[2];
    int cur;
    int spawned;
    const PW *wr, *wl; /* +0x2f8 / +0x2fc: the weapons the body last took */
    float move_dir, turn_speed, move_speed, turn_type, move_type; /* +0x100 .. +0x110 */
    float posture, weapon_type, dual, dual_reload;                /* +0x114 .. +0x120 */
    float rate_s, speed_s, dir_s;                                 /* +0x13c, +0x140, +0x144 */
    float M1[16], M2[16];         /* +0x150 the player node's world at the last second pass, +0x190 the one before */
    float dt;                     /* +0x1e0 */
    uint32_t pw_flags;            /* +0x1d8 the power-ups (multiplayer pickups: 0 in the campaign) */
    uint8_t crouch_last, stunned; /* +0x2e8, +0x2e9 */
    float speeds[6];              /* PlayerTuning +0 / +4 / +8 / +0x1c / +0x20 / +0x24 (the player's +0xe0) */
    int mode;                     /* AV_* */
    /* per PLAYERWEAPON definition
     * (g_pwd): its gun logic's mesh (the staticMesh, eagl_chars_gun_mesh index), the inverse
     * of its HoldPoint locators 0x4c83c769 (JO_object_R) / 0xd58a96d3 (JO_object_L), and its muzzle locator 0xe6e804d5
     * as it stands */
    struct {
        int mesh;
        int ok[2];
        float Hi[2][16];
        int muz_ok;
        float muz[16];
    } *gdef;
    /* the MP models the guns take (av_gdefs), gun meshes g_nnwd + pickups + shells + k */
    char mpm[16][48];
    int nmpm;
    char mp_viv[200], mp_rtc[200]; /* AV_MAP's level.viv and symbols.rtc (main.c builds the MP models from them) */
    uint32_t mrand;                /* GERA: the muzzle copies' seeds (not the game's generator: see av_muzzle) */
    int nmuz;                      /* GERA log: muzzle copies made */
    /* GERA: the avatar sat out while the debug menu had it Off (no steps,
     * no actions, no spawn): (re)spawned where the player stands at its first step after
     * it is turned on again (av_live / av_resync) */
    int sync;
    /* GERA: the debug menu's experimental Third Person camera (av_tp_view):
     * the avatar runs and is drawn whole (av_mode: Body + Head) while it is on */
    int tp;
    /* MPProperties' deathCam* tunings (.. +0xc0, read by av_load from AV_MAP) */
    AvDcTune dct;
    /* the player's death camera (the player's +0x1218 .. +0x1250) */
    struct {
        int on;         /* +0x1218 (+0x121c = -1: the computed camera, the only kind made here) */
        float h, speed; /* +0x1220 the height over the target, +0x1224 the camera's speed */
        float fwd[3];   /* +0x1230 the player node's forward row at the start (+0x50) */
        /* +0x1240 the orbit angle, +0x1244 the distance, +0x1248 the distance kept (far limit) */
        float ang, dist, cur;
        float t, minz; /* +0x124c the time under the floor, +0x1250 the lowest height so far */
        /* GERA: the step's camera matrix (the camera node's local) */
        int have;
        float M[16];
    } dc;
    struct {
        int have;
        float cur;
        float M[16];
    } tpv;                   /* GERA: the shoulder view's kept distance and matrix */
} g_av = { .mode = AV_OFF }; /* (the avatar off by default; the debug menu turns it on) */
static void av_msg(int id);
static void av_restart(void);
static void av_dc_start(void);
/* GERA: the avatar runs only while the debug menu draws it. Off, it is dormant: no node pass, no body
 * updates, no actions from the player, no spawn (the original's campaign has no avatar at all, so nothing outside it
 * may depend on it: its draws, gun draws and muzzle copies were already Off-gated; its graphs' RandomOperators and loop
 * counts draw from the game's one rand() state, eagl_crt_rand, which the dormant avatar now leaves alone). */
/* the draw mode in use: the menu's, or Body + Head while the Third Person camera is on (the camera is outside the head)
 */
static int av_mode(void) {
    return g_av.tp ? AV_FULL : g_av.mode;
}
static int av_live(void) {
    if (g_av.on && av_mode() == AV_OFF) g_av.sync = 1;
    return g_av.on && av_mode() != AV_OFF;
}
static void av_gun_detach(AvBody *b, int h);
/* ---- the bodies' animation component (at the body's +0xe0) */
#define AV_LIS_ROOT 1 /* listener ids: the base track 1, the layers 2 + index */
static void av_graph_msg_l(void *u, const char *msg, int l) {
    AvBody *b = u;
    (void)msg;
    if (l == AV_LIS_ROOT)
        b->comp_pend++;
    else if (l >= 2 && l < 6)
        b->lay[l - 2].comp_pend++;
}
/* the graph variables: CAvatarBody's lookup (the avatar's): the avatar's map
 * (PlayerMoveSpeed +0x108, PlayerMoveDir +0x100, TurnSpeed +0x104, TurnType +0x10c, MoveType +0x110, and the
 * getters that compute theirs first: PostureType, WeaponType, DualWeild, DualReload); any other name goes to the player
 * node's (the player AI's blackboard: no such name in
 * these graphs) */
static const char *av_class(void);
static int av_var(void *u, const char *name, double *v) {
    (void)u;
    if (!strcmp(name, "PlayerMoveSpeed")) {
        *v = g_av.move_speed;
        return 1;
    }
    if (!strcmp(name, "PlayerMoveDir")) {
        *v = g_av.move_dir;
        return 1;
    }
    if (!strcmp(name, "TurnSpeed")) {
        *v = g_av.turn_speed;
        return 1;
    }
    if (!strcmp(name, "TurnType")) {
        *v = g_av.turn_type;
        return 1;
    }
    if (!strcmp(name, "MoveType")) {
        *v = g_av.move_type;
        return 1;
    }
    if (!strcmp(name, "PostureType")) {
        g_av.posture = (g_ph.flags & 1u) ? 0.0f : 1.0f;
        *v = g_av.posture;
        return 1;
    }
    if (!strcmp(name, "WeaponType")) { /* none 3, two weapons 2, the RPG 1, others 0 */
        g_av.weapon_type = !g_av.wr ? 3.0f : g_av.wl ? 2.0f : !strncmp(g_av.wr->def->folder, "RPG", 4) ? 1.0f : 0.0f;
        *v = g_av.weapon_type;
        return 1;
    }
    if (!strcmp(name, "DualWeild")) {
        g_av.dual = !strcmp(av_class(), "DualWield") ? 1.0f : 0.0f;
        *v = g_av.dual;
        return 1;
    }
    if (!strcmp(name, "DualReload")) { /* both weapons reloading (= 5) */
        g_av.dual_reload = g_av.wr && g_av.wl && g_av.wr->anim_state == 5 && g_av.wl->anim_state == 5 ? 1.0f : 0.0f;
        *v = g_av.dual_reload;
        return 1;
    }
    return 0;
}
/* the bodies' animation events: the character listeners as the soldiers': 0xca00 / 0xca0a /
 * 0xca13 movement sounds, 0xcaf0 the alias on the body, 0xcb2b the weapons' drop (the gun logics dropped as pickups).
 * In the campaign they would add sounds and pickups the
 * original's single player never has: logged only. */
static void av_event(void *ctx, int type, uint32_t value) {
    AvBody *b = ctx;
    /* the player's right / left weapons off JO_object_R /
     * JO_object_L; dropping them as pickups
     * is not done */
    if (type == 0xcb2b) {
        if (g_slot.r) av_gun_detach(b, 0);
        if (g_slot.l) av_gun_detach(b, 1);
    }
    static uint8_t seen[0x400];
    int k = (type - 0xc800) & 0x3ff;
    if (!seen[k]) {
        seen[k] = 1;
        logf_("avatar: animation event %04x (%08x): %s", type, (unsigned)value,
              type == 0xcb2b ? "the guns off the hands (not dropped in single player)"
                             : "not acted on in single player");
    }
}
/* the graphs' C functions: GetHitLocation: not an AI character, a CAvatarBody -> its +0xce4, the last hit's location: 9
 * from the character's; only the bodies' own
 * bullet hits write it, and here they take none (the player's boxes do). SetStateChoice is eagl_graph's; the
 * lookup is the soldiers' (npc_has). */
static int av_call(void *u, const char *name, const double *a, int n, double *r) {
    (void)u;
    (void)a;
    (void)n;
    if (!strcmp(name, "GetHitLocation")) {
        r[0] = 9.0;
        return 1;
    }
    return 0;
}
static EaglGraphEnv av_env(AvBody *b) {
    EaglGraphEnv e;
    memset(&e, 0, sizeof(e));
    e.bank = &g_av.bank;
    e.skel = &g_ct[g_av.ct].skel;
    e.lua.u = b;
    e.lua.var = av_var;
    e.lua.has_fn = npc_has;
    e.lua.call = av_call;
    e.ev = av_event;
    e.evctx = b;
    e.msg_l = av_graph_msg_l;
    e.msg_hold = 1;
    return e;
}
static const AsoFile *av_aso(const char *ref) {
    const AsoFile *f = aso_file(ref);
    return f && f->b ? f : NULL;
}
/* the component's Play: the entry instantiated now; blend 0 replaces the track's root, any other cross-fades
 * from it; a layer's request also activates it. Returns 1 when the entry exists. */
static int av_play_track(AvBody *b, VmTrack **slot, const char *ref, float blend, int lis) {
    const AsoFile *f = av_aso(ref);
    const char *colon = strrchr(ref, ':');
    if (!f || !g_av.have_bank) {
        logf_("avatar: %s: no .aso", ref);
        return 0;
    }
    int idx = eagl_graph_entry_index(f->b, f->size, colon ? colon + 1 : NULL);
    if (idx < 0) {
        logf_("avatar: %s: no such entry", ref);
        return 0;
    }
    EaglGraphEnv e = av_env(b);
    int approx = 0;
    EaglGNode *g = eagl_graph_start_index(f->b, f->size, idx, &e, &approx);
    if (!g) {
        logf_("avatar: %s: entry %d not instantiated", ref, idx);
        return 0;
    }
    eagl_graph_set_listener(g, lis);
    VmTrack *t = calloc(1, sizeof(VmTrack));
    t->g = g;
    t->aso = f->b;
    t->aso_size = f->size;
    t->entry = idx;
    if (blend != 0.0f && *slot) {
        t->old = *slot;
        t->dur = t->rem = blend;
    } else
        track_free(*slot);
    *slot = t;
    return 1;
}
/* body: modes 2..5 play on the masked layers (slot 2 the upper body
 * 3 the legs, 4 the left arm, 5 the right arm) with the given blend and activate
 * the layer; any other mode on the base track with BLEND, the blend argument unused */
static int av_body_play(AvBody *b, const char *ref, int completion, int mode, float blend) {
    if (!ref || !*ref) return 1;
    int li = mode == 3 ? 0 : mode == 2 ? 1 : mode == 4 ? 2 : mode == 5 ? 3 : -1;
    if (li < 0) {
        if (!av_play_track(b, &b->cur, ref, BLEND, AV_LIS_ROOT)) return 0;
        if (!b->cur->old) eagl_skel_rest(&g_ct[g_av.ct].skel, b->pose);
        b->comp = completion;
        b->comp_pend = 0;
        snprintf(b->ref, sizeof(b->ref), "%s", ref);
    } else {
        AvLayer *L = &b->lay[li];
        if (!av_play_track(b, &L->t, ref, blend, 2 + li)) return 0;
        L->on = 1;
        L->comp = completion;
        L->comp_pend = 0;
        snprintf(L->entry, sizeof(L->entry), "%s", ref);
    }
    if (g_av.logged < 400) {
        g_av.logged++;
        logf_("avatar: body %d plays %s (mode %d, completion %#x, blend %.2f)", (int)(b - g_av.body), ref, mode,
              (unsigned)completion, blend);
    }
    return 1;
}
/* body: the base track (listener +0x2b0, completion +0x2b4), BLEND */
static int av_body_play_base(AvBody *b, const char *ref, int completion) {
    return av_body_play(b, ref, completion, 0, 0.0f);
}
/* the layer deactivated (it fades out) */
static void av_layer_off(AvBody *b, int mode) {
    int li = mode == 3 ? 0 : mode == 2 ? 1 : mode == 4 ? 2 : mode == 5 ? 3 : -1;
    if (li >= 0) b->lay[li].on = 0;
}
/* the component's update: its dt is the step's x the rate (+0x1c); the base track, then the masked layers in
 * the map's order (weights +- 8 x dt, as the arms' pose_layers), then the root motion out of the pose (the
 * extraction is on in every component; the body's placement is the player node's) */
static void av_body_anim(AvBody *b, float dt) {
    const EaglSkel *sk = &g_ct[g_av.ct].skel;
    int n = (int)sk->n;
    float cdt = dt * b->rate;
    EaglGraphEnv e = av_env(b);
    if (b->cur) {
        track_update(b->cur, &e, cdt, b->pose, n);
        /* the track's loop */
        if (!b->cur->done && !b->cur->fading && b->cur->aso && !eagl_graph_playing(b->cur->g)) {
            int idx = eagl_graph_entry_now(b->cur->g);
            if (idx < 0) idx = b->cur->entry;
            int approx = 0;
            EaglGNode *ng = idx >= 0 ? eagl_graph_start_index(b->cur->aso, b->cur->aso_size, idx, &e, &approx) : NULL;
            if (ng) eagl_graph_set_listener(ng, eagl_graph_root_listener(b->cur->g));
            if (ng && eagl_graph_playing(ng)) {
                eagl_graph_free(b->cur->g);
                b->cur->g = ng;
                b->cur->entry = idx;
            } else {
                eagl_graph_free(ng);
                b->cur->done = 1;
            }
        }
    } else
        eagl_skel_rest(sk, b->pose);
    for (int i = 0; i < 4; i++) {
        AvLayer *L = &b->lay[i];
        if (!L->t || !g_av.mask[i]) continue;
        if (L->on) {
            if (L->w < 1.0f) L->w += cdt * 8.0f;
        } else if (0.0f < L->w)
            L->w -= cdt * 8.0f;
        if (L->w > 1.0f) L->w = 1.0f;
        if (L->w <= 0.0f) {
            L->w = 0.0f;
            continue;
        }
        if (!b->ltmp) b->ltmp = calloc(n, sizeof(EaglJointPose));
        memcpy(b->ltmp, b->pose, n * sizeof(EaglJointPose));
        track_update(L->t, &e, cdt, b->ltmp, n);
        if (!L->t->done && !L->t->fading && L->t->aso && !eagl_graph_playing(L->t->g)) {
            int idx = eagl_graph_entry_now(L->t->g);
            if (idx < 0) idx = L->t->entry;
            int approx = 0;
            EaglGNode *ng = idx >= 0 ? eagl_graph_start_index(L->t->aso, L->t->aso_size, idx, &e, &approx) : NULL;
            if (ng) eagl_graph_set_listener(ng, eagl_graph_root_listener(L->t->g));
            if (ng && eagl_graph_playing(ng)) {
                eagl_graph_free(L->t->g);
                L->t->g = ng;
                L->t->entry = idx;
            } else {
                eagl_graph_free(ng);
                L->t->done = 1;
            }
        }
        for (int j = 0; j < n; j++) {
            if (!g_av.mask[i][j]) continue;
            if (L->w >= 1.0f) {
                b->pose[j] = b->ltmp[j];
                continue;
            }
            quat_nlerp(L->w, b->pose[j].q, b->ltmp[j].q, b->pose[j].q);
            for (int k = 0; k < 3; k++) b->pose[j].p[k] += (b->ltmp[j].p[k] - b->pose[j].p[k]) * L->w;
        }
    }
    b->pose[0].q[0] = b->pose[0].q[1] = b->pose[0].q[2] = 0;
    b->pose[0].q[3] = 1;
    b->pose[0].p[0] = b->pose[0].p[1] = b->pose[0].p[2] = 0;
}
/* the bodies' completion handler, from the listener (a completion >= 0; that listener
 * also sends it to the player's script: not here, the single player's FirstPersonViewScript never gets them): 0x23 /
 * 0x1c7 / 0x1c9 deactivate the upper-body layer (slot 2), then; the others go to the body itself (no handler)
 * and */
static void av_body_done(AvBody *b, int id) {
    if (g_av.logged < 400) {
        g_av.logged++;
        logf_("avatar: body %d completion %#x", (int)(b - g_av.body), (unsigned)id);
    }
    if (id == 0x23 || id == 0x1c7 || id == 0x1c9) av_layer_off(b, 2);
    if (b == &g_av.body[g_av.cur]) av_msg(id);
}
static void av_body_completions(AvBody *b) {
    while (b->comp_pend > 0) {
        b->comp_pend--;
        if (b->comp >= 0) av_body_done(b, b->comp);
    }
    for (int i = 0; i < 4; i++)
        while (b->lay[i].comp_pend > 0) {
            b->lay[i].comp_pend--;
            if (b->lay[i].comp >= 0) av_body_done(b, b->lay[i].comp);
        }
}
/* the body's: fading out (+0xe98 == 0) until the fade's value is 0, then +0xe98 = 1 and
 * hidden; otherwise the character step (the component's update) */
static void av_body_step(AvBody *b, float dt) {
    if (b->e98 == 0) {
        float v = 0.0f, start = b->fade.dur * b->fade.frac;
        if (start < b->fade.t) {
            v = (b->fade.t - start) / ((1.0f - b->fade.frac) * b->fade.dur);
            if (1.0f <= v) v = 1.0f;
        }
        if (1.0f - v == 0.0f) {
            b->fade.mode = 0;
            b->e98 = 1;
            b->shown = 0;
            return;
        }
        b->fade.t += dt;
    }
    av_body_anim(b, dt);
}
static float av_body_alpha(const AvBody *b) { /* (fading out: 1 - v) */
    if (!b->fade.mode) return 1.0f;
    float v = 0.0f, start = b->fade.dur * b->fade.frac;
    if (start < b->fade.t) {
        v = (b->fade.t - start) / ((1.0f - b->fade.frac) * b->fade.dur);
        if (1.0f <= v) v = 1.0f;
    }
    return 1.0f - v;
}
/* on the current body: on -> (the fade out), +0xe98 = 0, +0xeb0 = -1;
 * off -> +0xe98 = 2 (the team colour: multiplayer only) */
static void av_body_fade(AvBody *b, int on) {
    if (on) {
        if (!(b->fade.mode == 2 && b->fade.frac * b->fade.dur <= b->fade.t)) {
            b->fade.mode = 2;
            b->fade.t = 0;
            b->fade.dur = 20.0f;
            b->fade.frac = 0.8f;
        }
        b->e98 = 0;
    } else
        b->e98 = 2;
}

/* ---- the avatar's names (the class;: the actions' file) */
static const char *av_class(void) {
    if (!g_av.wr) return "Melee";
    if (g_av.wl && strncmp(g_av.wl->def->folder, "GrenadeHE", 10)) return "DualWield";
    const char *f = g_av.wr->def->folder;
    if (!strncmp(f, "RPG", 4) || !strncmp(f, "Minigun", 8)) return "HeavyAssault";
    if (!strncmp(f, "AssaultRifle", 13) || !strncmp(f, "SniperRifle", 12) || !strncmp(f, "Omen", 5)) return "Rifle";
    return "Pistols";
}
static const char *av_actions(void) {
    if (!g_av.wr) return "Melee";
    if (g_av.wl) return "DualWeild";
    const char *f = g_av.wr->def->folder;
    if (!strncmp(f, "RPG", 4) || !strncmp(f, "AssaultRifle", 13)) return f;
    return "DEagle";
}
/* the body's attach: nothing when the slot is in
 * use (+0x7d8); the slot's joint (the body's skeleton +0x110); the gun's with +0xb8
 * = 1, +0xb4 = 3 (attach mode 3: world = local +0x30 x joint x the body's +0x70); the hold locator of the
 * gun's own mesh (+0xf4 -> +4: .msh +0x30 count, 0x50-byte records from +0x50, hash +0x40) inverted into
 * +0x790 and the gun's local (+0x30). (then puts the gun's render node among the body
 * render node's children: it draws with the body, lit like it.) */
static void av_gun_attach(AvBody *b, int h, const PW *w) {
    if (!w || !w->def || b->gun[h].on || !g_av.gdef) return;
    int gi = (int)(w->def - g_pwd);
    if (gi < 0 || gi >= g_npwd || g_av.gdef[gi].mesh < 0) return; /* (no staticMesh: none in the campaign's data) */
    int j = eagl_skel_find(&g_ct[g_av.ct].skel, h ? "JO_object_L" : "JO_object_R");
    if (j < 0) return;
    b->gun[h].on = 1;
    b->gun[h].w = w;
    b->gun[h].joint = j;
    /* (the gun's render node a child of the body's, +0xd20): the node's copies the body node's light-volume sampler
     * (+0xa0: volumes, transition, cached sample and
     * its valid flag) into the gun node's (+0xc0). The gun logic's proximity entity (+0x178) is not touched: GERA's
     * sampler also carries that entity's trigger containment (in[]), which stays the gun's own */
    {
        PW *pw = (PW *)w;
        uint32_t in0 = pw->irr.in[0], in1 = pw->irr.in[1];
        pw->irr = b->irr;
        pw->irr.in[0] = in0;
        pw->irr.in[1] = in1;
    }
    if (g_av.gdef[gi].ok[h]) memcpy(b->gun[h].L, g_av.gdef[gi].Hi[h], 64);
    /* (+0x30 untouched: every campaign gun
     * mesh has both locators) */
    else
        for (int i = 0; i < 16; i++) b->gun[h].L[i] = (i % 5) ? 0.0f : 1.0f;
}
/* the body's detach: the slot cleared (its gun's render node off the
 * body's children) */
static void av_gun_detach(AvBody *b, int h) {
    b->gun[h].on = 0;
    b->gun[h].w = NULL;
}
/* the weapons the body holds, from the player's; returns 1 when either changed (nothing
 * without a player +0x148 or a current body +0x2ec). The right one is taken first. A new left weapon: the old one's
 * JO_object_L detached when there was one; the new one, unless its AnimFolder (+0x3a2) is GrenadeHE, has its gun logic
 * attached to JO_object_L with HoldPoint 0xd58a96d3, then that local (+0x30) turned by pi about its Y
 * (R x M, the translation kept; R = diag(-1, 1, -1) up to the sin table's rounding) and moved by
 * (0.06, 0.025, 0), set again, and its node's fade started (render node: fade-in, length 0, so shown at once; its test
 * then picks the lit variant 4). Then, when anything
 * changed, JO_object_R is detached and the right weapon's gun logic attached there with HoldPoint 0x4c83c769, moved by
 * the class's offset (HeavyAssault (0.09, 0, 0), Pistols (-0.06, 0.025, 0), DualWield (-0.05, 0.04, 0), Rifle
 * (0.03, 0, 0), Melee none), set and faded in the same way.
 * Not done: before each attach the original runs the gun logic's update once (a second of its fire /
 * burst timers, accuracy recovery +0x2b4 and muzzle-timer flags): a change to the player's own weapons that the
 * campaign never has. The gun's node is shown by the weapon's (the gun
 * logic's), not by +0x3c2 (no +0x3c2 writer touches it): a held weapon's (drawn and enabled) stays
 * shown while the first-person one is hidden (ScriptedGagHidePlayerWeapon, the 0x800000 lock). */
static void av_attach_left(AvBody *b, const PW *w) {
    av_gun_attach(b, 1, w);
    if (!b->gun[1].on) return;
    float *L = b->gun[1].L;
    for (int c = 0; c < 3; c++) {
        L[c] = -L[c];
        L[8 + c] = -L[8 + c];
    } /* R x M: rows 0 and 2 negated */
    L[12] += 0.06f;
    L[13] += 0.025f;
}
static void av_attach_right(AvBody *b, const PW *w) {
    av_gun_attach(b, 0, w);
    if (!b->gun[0].on) return;
    const char *c = av_class();
    float o[3] = { 0, 0, 0 };
    if (!strcmp(c, "HeavyAssault"))
        o[0] = 0.09f;
    else if (!strcmp(c, "Pistols")) {
        o[0] = -0.06f;
        o[1] = 0.025f;
    } else if (!strcmp(c, "DualWield")) {
        o[0] = -0.05f;
        o[1] = 0.04f;
    } else if (!strcmp(c, "Rifle"))
        o[0] = 0.03f;
    for (int k = 0; k < 3; k++) b->gun[0].L[12 + k] += o[k];
}
static int av_weapons(void) {
    if (!g_av.on) return 0;
    AvBody *b = &g_av.body[g_av.cur];
    int changed = 0;
    if (g_av.wr != g_slot.r) {
        g_av.wr = g_slot.r;
        changed = 1;
    }
    if (g_av.wl != g_slot.l) {
        changed = 1;
        if (g_av.wl) av_gun_detach(b, 1);
        g_av.wl = g_slot.l;
        if (g_av.wl && strncmp(g_av.wl->def->folder, "GrenadeHE", 10)) av_attach_left(b, g_av.wl);
    } else if (!changed)
        return 0;
    av_gun_detach(b, 0);
    if (g_av.wr) av_attach_right(b, g_av.wr);
    if (g_av.logged < 400) {
        g_av.logged++;
        logf_("avatar: weapons %s / %s (class %s); guns on body %d: R %s, L %s", g_av.wr ? g_av.wr->def->folder : "-",
              g_av.wl ? g_av.wl->def->folder : "-", av_class(), g_av.cur,
              b->gun[0].on ? eagl_chars_gun_mesh(g_av.gdef[b->gun[0].w->def - g_pwd].mesh) : "-",
              b->gun[1].on ? eagl_chars_gun_mesh(g_av.gdef[b->gun[1].w->def - g_pwd].mesh) : "-");
    }
    return changed;
}
/* the guns as drawn (with the bodies, eagl_chars_gun_draws): world = L x the joint (model space) x the body; only while
 * the avatar is drawn (the debug menu's mode, the body shown) and the weapon's gun-logic node is shown (GERA's drawn /
 * enabled, which always move together on a held weapon) */
static int av_gun_draws(EaglGunDraw *out, int n, int max) {
    if (!g_av.on || !g_av.spawned || av_mode() == AV_OFF) return n;
    for (int k = 0; k < 2; k++) {
        const AvBody *b = &g_av.body[k];
        if (!b->shown || !b->Wm) continue;
        for (int h = 0; h < 2 && n < max; h++) {
            const PW *w = b->gun[h].w;
            if (!b->gun[h].on || !w || !w->drawn || !w->enabled) continue;
            EaglGunDraw *d = &out[n++];
            d->mesh = g_av.gdef[w->def - g_pwd].mesh;
            mat4_mul(b->gun[h].L, b->Wm[b->gun[h].joint], d->M);
            mat4_mul(d->M, b->M, d->M);
            gun_light(d, &((PW *)w)->irr, 1, 0); /* (the gun logic's mesh record: lit) */
        }
    }
    return n;
}
/* The muzzle effects' copies on the avatar. The first-person spawn
 * (both of its callers: the weapon's update and the by-index, event cb2e), once its system exists,
 * takes the player; when the player has an avatar (+0x108), its current body
 * (+0x2ec, = this - 0x10) gets:
 *  -: a new system (the same
 *    definition, pool, seed draw and scene add as the first-person one), then its(gun logic, no
 *    local, no joint, 0xe6e804d5): the joint is the gun mesh's locator of that hash (gun logic = itself, +0xf4
 * -> +4: the original finds the record, its 4x4 as it stands, not inverted; none -> no joint, the gun's frame), local =
 *    identity, world = the gun's for now, attach mode 3: world = locator x the gun logic's world;
 *  - its render node +0x7d = the body's viewport, flags bit 0 set, bit 1 clear: drawn in every viewport but its owner's
 *    the first-person system's (bits 0 and 1) only in the owner's;
 *  - moved under the gun logic in the scene tree, then at once
 *    (eagl_parts_post_now).
 * No light or muzzle mesh is copied (MuzzleMeshs loop are first person only).
 * GERA: drawn in the player's view (the avatar is drawn there: see the top of this file), and only while the avatar is
 * drawn (mode not Off, the body shown, the weapon's gun attached to it). Kept single player:
 * the copy takes no draw from the game's generator (its seed is av_rand's) and no slot of the campaign's pool
 * (eagl_parts_create_aux), so every campaign system and random draw is as without the avatar. The scene-tree move only
 * orders updates (sprite systems are regenerated from their seed: no effect). The 4 contexts below are the parent
 * links: body x hand, with the gun that fired; a link whose gun is gone (detached, another gun, the avatar unloaded)
 * leaves the system where it was. */
static struct AvMuzCtx {
    int body, h;
    const PW *w;
} g_av_muzctx[2][2];
static uint32_t av_rand(void) {
    g_av.mrand = g_av.mrand * 0x41c64e6du + 0x3039u;
    return g_av.mrand >> 1;
}
static int av_muz_parent(void *ctx, float M[16]) {
    const struct AvMuzCtx *c = ctx;
    if (!g_av.on || !g_av.gdef) return 0;
    const AvBody *b = &g_av.body[c->body];
    if (!b->Wm || !b->gun[c->h].on || b->gun[c->h].w != c->w) return 0;
    int gi = (int)(c->w->def - g_pwd);
    float G[16];
    mat4_mul(b->gun[c->h].L, b->Wm[b->gun[c->h].joint], G); /* the gun's world, as av_gun_draws */
    mat4_mul(G, b->M, G);
    if (g_av.gdef[gi].muz_ok)
        mat4_mul(g_av.gdef[gi].muz, G, M);
    else
        memcpy(M, G, 64);
    return 1;
}
static void av_muzzle(const PW *w, uint32_t type) {
    if (!g_parts || !w || !g_av.on || !g_av.spawned || av_mode() == AV_OFF || !g_av.gdef) return;
    AvBody *b = &g_av.body[g_av.cur];
    int h = b->gun[0].on && b->gun[0].w == w ? 0 : b->gun[1].on && b->gun[1].w == w ? 1 : -1;
    if (!b->shown || !b->Wm || h < 0) return;
    int ph = eagl_parts_create_aux(g_parts, type, av_rand());
    if (ph < 0) {
        if (g_av.logged < 400) {
            g_av.logged++;
            logf_("avatar: muzzle copy %08x refused", (unsigned)type);
        }
        return;
    }
    struct AvMuzCtx *c = &g_av_muzctx[g_av.cur][h];
    c->body = g_av.cur;
    c->h = h;
    c->w = w;
    eagl_parts_attach_reset(g_parts, ph, av_muz_parent, c);
    eagl_parts_post_now(g_parts, ph);
    if (++g_av.nmuz <= 3 || g_av.nmuz % 50 == 0) {
        float M[16];
        if (av_muz_parent(c, M))
            logf_("avatar: muzzle copy %d (%08x) on body %d %s at (%.3f %.3f %.3f) dir (%.3f %.3f %.3f)", g_av.nmuz,
                  (unsigned)type, g_av.cur, h ? "L" : "R", M[12], M[13], M[14], M[4], M[5], M[6]);
    }
}
static const char *av_posture(void) {
    return (g_ph.flags & 1u) ? "Crouched" : "Stand";
}
/* "MultiplayerAvatar" + name on the current body */
static void av_action(const char *name, int mode, int completion, float blend) {
    if (!av_live() || !name || !*name) return;
    char r[128];
    snprintf(r, sizeof(r), "MultiplayerAvatar%s", name);
    av_body_play(&g_av.body[g_av.cur], r, completion, mode, blend);
}
/* the animation messages. 0x10 (a trigger up, EndFire): in the idle state the idle again; 0x1c9 (a grenade throw's or a
 * raise's end): the idle on the base track, state 2 */
static void av_msg(int id) {
    if (!av_live()) return;
    AvBody *b = &g_av.body[g_av.cur];
    char r[96];
    snprintf(r, sizeof(r), "MultiplayerAvatarIdle%s:%s", av_class(), av_posture());
    if (id == 0x10) {
        if (b->st == 2) av_body_play_base(b, r, -1);
    } else if (id == 0x1c9) {
        av_body_play(b, r, -1, 0, 0.0f);
        b->st = 2;
    }
}

/* ---- the avatar's events from the player (GERA's ports of their callers) */
/* third-person part (fire and the other hand actions): the left hand with the grenade weapon there throws
 * ("Actions<the right weapon's folder>:GrenadeThrow"), "Idle" plays nothing, others "Actions<that hand's folder>:
 * <name><Right|Left>"; mode 2, completion 0x23, BLEND */
static void av_hand_action(int hand, const char *name) {
    if (!av_live()) return;
    char r[96];
    if (!hand && g_slot.l && !strncmp(g_slot.l->def->folder, "GrenadeHE", 10)) {
        /* (the original reads the right weapon's folder: none, no request) */
        if (!g_slot.r) return;
        snprintf(r, sizeof(r), "Actions%s:%s", g_slot.r->def->folder, "GrenadeThrow");
    } else {
        if (!strncmp(name, "Idle", 5)) return;
        const PW *w = hand ? g_slot.r : g_slot.l;
        if (!w) return;
        snprintf(r, sizeof(r), "Actions%s:%s%s", w->def->folder, name, hand ? "Right" : "Left");
    }
    av_action(r, 2, 0x23, BLEND);
}
/* the reload. The left hand's grenade weapon: nothing; the proximity mine: nothing; otherwise "Actions
 * <folder>:Reload<Right|Left>" ("...Fast" with the avatar's +0x1d8 bit 4, a power-up), mode 2, completion 0x23, no
 * blend */
static void av_reload(int hand) {
    if (!av_live()) return;
    const PW *w = hand ? g_slot.r : g_slot.l;
    if (!w) return;
    if (!hand && !strncmp(w->def->folder, "GrenadeHE", 10)) return;
    if (!strncmp(w->def->folder, "ProximityMine", 14)) return;
    char r[96];
    snprintf(r, sizeof(r), (g_av.pw_flags & 0x10u) ? "Actions%s:Reload%sFast" : "Actions%s:Reload%s", w->def->folder,
             hand ? "Right" : "Left");
    av_action(r, 2, 0x23, 0.0f);
}
/* the punches ("<class>Melee:<entry>", then) */
static void av_punch(const char *entry) {
    if (!av_live()) return;
    char r[96];
    snprintf(r, sizeof(r), "%sMelee:%s", av_class(), entry);
    av_action(r, 2, 0x23, 0.0f);
}
/* the left weapon's Fire when it is the grenade weapon: the body's "MultiplayerAvatarActionsDEagle:
 * GrenadeThrow", completion 0x23, mode 2, BLEND (after own request) */
static void av_grenade_fire(void) {
    if (!av_live()) return;
    av_body_play(&g_av.body[g_av.cur], "MultiplayerAvatarActionsDEagle:GrenadeThrow", 0x23, 2, BLEND);
}
/* the controller's left trigger (action 0x1b held) on the avatar: its. With the player alive, no
 * left weapon, a grenade weapon (+0x260) and the player's +0x240 bit 27 (set by the controller while the left trigger
 * is up), unless the right weapon is the assault rifle or the RPG: bit 27 cleared and "MultiplayerAvatarActions
 * <>:GrenadeThrow", mode 2, completion 0x1c9, no blend */
static void av_left_trigger(void) {
    if (!av_live() || !eagl_chars_player_alive() || g_slot.l || !g_slot.g || !(g_ph.flags & 0x8000000u)) return;
    if (g_av.wr && (!strncmp(g_av.wr->def->folder, "AssaultRifle", 13) || !strncmp(g_av.wr->def->folder, "RPG", 4)))
        return;
    g_ph.flags &= ~0x8000000u;
    char r[96];
    snprintf(r, sizeof(r), "MultiplayerAvatarActions%s:GrenadeThrow", av_actions());
    av_body_play(&g_av.body[g_av.cur], r, 0x1c9, 2, 0.0f);
}
/* (the FirstPersonViewScript root's damage 0x2e): with the player's health still above 0 after it, the avatar's
 * "MultiplayerAvatarHitReactions<class>:Reaction", mode 2, completion 0x23 */
static void av_hit(void) {
    if (!av_live() || !eagl_chars_player_alive()) return;
    char r[96];
    snprintf(r, sizeof(r), "MultiplayerAvatarHitReactions%s:Reaction", av_class());
    av_body_play(&g_av.body[g_av.cur], r, 0x23, 2, 0.0f);
}
/* (the right weapon's raise): with the player alive and the avatar not stunned
 */
static void av_raise_right(void) {
    if (!av_live() || !eagl_chars_player_alive() || g_av.stunned) return;
    av_weapons();
    av_msg(0x1c9);
}
/* DeadState's Enter: the avatar's. The body's (the
 * upper-body layer off), "MultiplayerAvatarDeaths" (its first entry; or the special death +0x300: only the network and
 * the DirectDamageTrigger's PlayerDeathAnimation, empty in the campaign) on the base track with no completion, state 4,
 * the power-up timers and flags cleared, (a pending ragdoll: none), +0xa94 = 0, (the team colour),
 * +0x2e9 = 0. Without +0x1218 the original then turns the multiplayer death camera on (av_dc_start). */
static void av_death(void) {
    if (!av_live()) return;
    AvBody *b = &g_av.body[g_av.cur];
    av_layer_off(b, 2);
    av_body_play_base(b, "MultiplayerAvatarDeaths", -1);
    b->st = 4;
    g_av.pw_flags = 0;
    g_av.stunned = 0;
    /* (then, without +0x1218, the death camera: GERA makes it only with the Third Person camera
     * on, the one view here that leaves the first person) */
    if (g_av.tp && !g_av.dc.on) av_dc_start();
}
/* DeadState's end: the avatar's: the current body's, the corpse's fade */
static void av_dead_over(void) {
    if (av_live()) av_body_fade(&g_av.body[g_av.cur], 1);
}
/* the player's yaw applied with the flag: TurnSpeed +0x104 = a (radians, + turning +Y
 * towards -X: GERA's yaw sense) */
void eagl_chars_avatar_turn(float a) {
    if (g_av.on) g_av.turn_speed = a;
}
void eagl_chars_avatar_mode(int m) {
    g_av.mode = m;
}
int eagl_chars_avatar_get_mode(void) {
    return g_av.mode;
}
int eagl_chars_avatar_loaded(void) {
    return g_av.on;
}

/* ---- the cameras: the multiplayer death camera and GERA's Third Person view
 * built on it. The original makes the death camera whenever the player has an avatar (+0x108, game types 4 / 5 only):
 * DeadState's Enter and the stun, each without +0x1218, call; the player's
 * post-physics pass steps it with while +0x1218 is set and +0x121c is -1; the
 * camera's re-attach to the player node clears +0x1218. gives the camera
 * viewport -1 (+0x3c4): the visibility test then hides the owner-only nodes (the arms, the first-person guns
 * and their muzzle effects: flags bits 0 + 1) and shows the others-only ones (the avatar's bodies, guns and muzzle
 * copies: bit 0 alone), and the player's own tracers draw (gate needs a viewport other than -1). */

/* (x, y) turned by a about z (x87 sin / cos of the float, stored as floats) */
static void av_rot_z(float v[3], float a) {
    float s = (float)sin((double)a), c = (float)cos((double)a);
    float x = v[0], y = v[1];
    v[0] = x * c - y * s;
    v[1] = y * c + x * s;
}
/* the world ray of both cameras: filter through world, (the layer-15 pairs: the
 * placed objects and the level's static triangles); 1 with the fraction when something is hit */
static int av_cam_ray(const float a[3], const float b[3], float *f) {
    float n[3];
    *f = 1.0f;
    return g_wray && g_wray(g_wray_ctx, a, b, 0xfu, f, n);
}
/* the target: the current body's joint 1 (JO_pelvis on GE2Human: skeleton +0x28 = the character's +0x138 model-space
 * matrices, the second one) through the body's world order of sums; the player node's
 * translation without a body */
static void av_dc_target(float T[3]) {
    const AvBody *b = g_av.spawned ? &g_av.body[g_av.cur] : NULL;
    if (!b || !b->Wm || g_ct[g_av.ct].skel.n < 2) {
        memcpy(T, &g_av.M1[12], 12);
        return;
    }
    const float *J = &b->Wm[1][12], *B = b->M;
    T[0] = J[0] * B[0] + J[2] * B[8] + J[1] * B[4] + B[12];
    T[1] = J[0] * B[1] + J[2] * B[9] + J[1] * B[5] + B[13];
    T[2] = J[0] * B[2] + J[2] * B[10] + J[1] * B[6] + B[14];
}
/* the computed death camera's start at the player node (+0x40: forward row +0x50, feet +0x70; GERA's M1,
 * the node's world as last placed). Up to four orbit angles a quarter turn apart are tried until the ray from the view
 * point to the camera is clear or hits 1.2 m or more away. As the original, each retry starts from the last try's view
 * point: the view point rises by deathCamPlayerViewOffsetZ and the camera's base by the same each time. */
static void av_dc_start(void) {
    const AvDcTune *k = &g_av.dct;
    const float *N = g_av.M1;
    g_av.dc.on = 1;
    g_av.dc.have = 0;
    g_av.dc.h = k->off_z;
    g_av.dc.dist = k->dist0;
    g_av.dc.speed = k->speed0;
    memcpy(g_av.dc.fwd, &N[4], 12);
    g_av.dc.cur = 999999.0f;
    g_av.dc.t = 0.0f;
    float T[3] = { N[12], N[13], N[14] };
    g_av.dc.minz = T[2] - 5.0f;
    g_av.dc.ang = 0.0f;
    float base = T[2], pz = T[2];
    int i;
    for (i = 0; i < 4; i++) {
        if (i) base = pz;
        pz = k->view_z + pz;
        base = base + g_av.dc.h;
        float d = 0.0f - g_av.dc.dist;
        float v[3] = { d * g_av.dc.fwd[0], g_av.dc.fwd[1] * d, g_av.dc.fwd[2] * d };
        av_rot_z(v, g_av.dc.ang);
        float P[3] = { T[0], T[1], pz }, C[3] = { v[0] + T[0], v[1] + T[1], v[2] + base };
        float D[3] = { C[0] - P[0], C[1] - P[1], C[2] - P[2] }, f;
        if (!av_cam_ray(P, C, &f)) break;
        double x = (double)f * D[0], y = (double)f * D[1], z = (double)f * D[2];
        if (!(1.2 > sqrt(x * x + y * y + z * z))) break; /* (x87: 1.2f against the unrounded length) */
        g_av.dc.ang = g_av.dc.ang + 1.5707964f;
    }
    logf_("avatar: death camera on: feet (%.2f %.2f %.2f), angle %.4f after %d tries", T[0], T[1], T[2],
          g_av.dc.ang, i < 4 ? i + 1 : 4);
}
/* one step of the computed death camera. The speed decays by deathCamDeceleration each step (as the
 * original, once per update: at 60 fps the decay is spread over the short steps, step60.h's step_pow); the height and
 * distance grow by it and the orbit turns with it. The camera sits behind the start's forward, turned by the angle,
 * looking at the target 0.25 m above the pelvis; a hit pulls it in to 0.05 short of the hit, lifts it and slows it.
 * The distance may shrink at once but grows back by at most deathCamFarMaxSpeed a step past the far threshold, and it
 * only sinks slowly below 5 m under the start (30 v-blanks to stop). */
static void av_dc_step(float vb) {
    const AvDcTune *k = &g_av.dct;
    if (!g_av.dc.on) return;
    g_av.dc.speed = step_pow(k->decel, vb) * g_av.dc.speed; /* (k^(vb / 2) on a short step only) */
    g_av.dc.h = g_av.dc.speed * vb + g_av.dc.h;
    g_av.dc.dist = g_av.dc.speed * vb + g_av.dc.dist;
    g_av.dc.ang = k->rot * g_av.dc.speed * vb + g_av.dc.ang;
    float T[3];
    av_dc_target(T);
    float P[3] = { T[0], T[1], k->view_z + T[2] };
    float base = g_av.dc.h + T[2], d = 0.0f - g_av.dc.dist;
    float v[3] = { d * g_av.dc.fwd[0], g_av.dc.fwd[1] * d, g_av.dc.fwd[2] * d };
    av_rot_z(v, g_av.dc.ang);
    float C[3] = { v[0] + T[0], v[1] + T[1], v[2] + base };
    float D[3] = { C[0] - P[0], C[1] - P[1], C[2] - P[2] }, f;
    if (av_cam_ray(P, C, &f)) {
        float s = f - 0.05f;
        D[0] = s * D[0];
        D[1] = D[1] * s;
        D[2] = D[2] * s;
        float g = 1.0f - f;
        g_av.dc.h = k->dodge_z * g * vb + g_av.dc.h;
        g_av.dc.speed = (1.0f - k->coll_decel * g) * g_av.dc.speed;
    }
    float len = (float)sqrt((double)D[0] * D[0] + (double)D[2] * D[2] + (double)D[1] * D[1]);
    if ((double)len > (double)k->far_thr + (double)g_av.dc.cur) {
        float over = len - (k->far_thr + g_av.dc.cur);
        float st = k->far_speed * over * vb;
        if (st > k->far_max) st = k->far_max;
        g_av.dc.cur = g_av.dc.cur + st;
        float l = (float)sqrt((double)D[0] * D[0] + (double)D[1] * D[1] + (double)D[2] * D[2]);
        if (l != 0.0f) {
            float r = 1.0f / l;
            D[0] *= r;
            D[1] *= r;
            D[2] *= r;
        }
        D[0] = g_av.dc.cur * D[0];
        D[1] = D[1] * g_av.dc.cur;
        D[2] = D[2] * g_av.dc.cur;
    } else
        g_av.dc.cur = len;
    C[0] = D[0] + P[0];
    C[1] = D[1] + P[1];
    C[2] = D[2] + P[2];
    if (g_av.dc.minz > C[2]) {
        g_av.dc.t = g_av.dc.t + vb;
        float q = 1.0f - g_av.dc.t / 30.0f;
        if (0.0f > q) q = 0.0f;
        C[2] = (C[2] - g_av.dc.minz) * q + g_av.dc.minz;
        g_av.dc.minz = C[2];
    }
    /* the look at P: forward = P - C, right = forward x z, up = right x forward (x87 lengths, SSE reciprocals) */
    float F[3] = { P[0] - C[0], P[1] - C[1], P[2] - C[2] };
    float fl = (float)sqrt((double)F[0] * F[0] + (double)F[2] * F[2] + (double)F[1] * F[1]);
    if (fl != 0.0f) {
        float r = 1.0f / fl;
        F[0] *= r;
        F[1] *= r;
        F[2] *= r;
    }
    float R[3] = { F[1] - F[2] * 0.0f, F[2] * 0.0f - F[0], F[0] * 0.0f - F[1] * 0.0f };
    float rl = (float)sqrt((double)R[2] * R[2] + (double)R[1] * R[1] + (double)R[0] * R[0]);
    /* GERA: straight above the target, no right row: the last matrix
     * stays (the original would make a degenerate one) */
    if (rl == 0.0f) return;
    {
        float r = 1.0f / rl;
        R[0] *= r;
        R[1] *= r;
        R[2] *= r;
    }
    float U[3] = { R[1] * F[2] - R[2] * F[1], R[2] * F[0] - F[2] * R[0], F[1] * R[0] - R[1] * F[0] };
    float *M = g_av.dc.M;
    M[0] = R[0];
    M[1] = R[1];
    M[2] = R[2];
    M[3] = 0.0f;
    M[4] = F[0];
    M[5] = F[1];
    M[6] = F[2];
    M[7] = 0.0f;
    M[8] = U[0];
    M[9] = U[1];
    M[10] = U[2];
    M[11] = 0.0f;
    M[12] = C[0];
    M[13] = C[1];
    M[14] = C[2];
    M[15] = 1.0f;
    g_av.dc.have = 1;
}

/* GERA's Third Person view (not in the original): over the right shoulder, looking where the player aims. The
 * first-person view (M160 x the node: the eye, crouch height included, the look's yaw / pitch) is the pivot; the camera
 * goes back, right and up in that view's own frame. From the death camera: the same layer-15 ray from the pivot to the
 * camera, the camera pulled in short of a hit (by 0.2 m, the death camera's 0.05 of its 4 m start distance), and a
 * distance that shrinks at once but grows back at a limited rate (here per v-blank, so 60 fps keeps the same speed). */
#define AV_TP_BACK 1.25f /* metres behind the eye */
#define AV_TP_SIDE 0.5f  /* metres to its right */
#define AV_TP_UP   0.1f  /* metres above it */
#define AV_TP_PAD  0.2f  /* kept short of a hit */
#define AV_TP_OUT                                                                                                      \
    0.1f                   /* the distance's way back out: this share of the gap a v-blank                             \
                            * (compounded, so any frame rate eases alike) */
#define AV_TP_OUT_MAX 0.1f /* ... at most these metres a v-blank */
static void av_tp_view(float M[16], float vb) {
    const float *P = &M[12];
    float D[3];
    for (int i = 0; i < 3; i++) D[i] = M[i] * AV_TP_SIDE - M[4 + i] * AV_TP_BACK + M[8 + i] * AV_TP_UP;
    float L = sqrtf(D[0] * D[0] + D[1] * D[1] + D[2] * D[2]);
    float C[3] = { P[0] + D[0], P[1] + D[1], P[2] + D[2] }, f, want = L;
    if (av_cam_ray(P, C, &f)) {
        want = f * L - AV_TP_PAD;
        if (want < 0.0f) want = 0.0f;
    }
    if (!g_av.tpv.have || want <= g_av.tpv.cur)
        g_av.tpv.cur = want;
    else {
        float st = (want - g_av.tpv.cur) * (1.0f - powf(1.0f - AV_TP_OUT, vb)), mx = AV_TP_OUT_MAX * vb;
        g_av.tpv.cur += st < mx ? st : mx;
        if (g_av.tpv.cur > want) g_av.tpv.cur = want;
    }
    g_av.tpv.have = 1;
    float s = L > 0.0f ? g_av.tpv.cur / L : 0.0f;
    M[12] = P[0] + D[0] * s;
    M[13] = P[1] + D[1] * s;
    M[14] = P[2] + D[2] * s;
}

/* the debug menu's Third Person switch (not saved; kept across levels like the MP Avatar mode) */
void eagl_chars_avatar_third_person(int on) {
    g_av.tp = on ? 1 : 0;
    g_av.tpv.have = 0;
    if (!g_av.tp) g_av.dc.on = 0;
}
int eagl_chars_avatar_get_third_person(void) {
    return g_av.tp;
}
/* the player's post-physics pass, before the avatar's second pass: the death camera's step */
void eagl_chars_avatar_cam_step(float vb) {
    if (!g_av.on || !g_av.tp || !g_av.dc.on) return;
    av_dc_step(vb);
}
/* the camera node's view: M in, the first-person view (rows right, forward, up, position); out, the death camera's or
 * the shoulder view. 1 when it was replaced: the view is then viewport -1's (no arms, no first-person muzzle effects,
 * the player's own tracers drawn). The first-person view stays on ladders and zip lines (the avatar has no poses for
 * them), while zoomed (the scope's overlay) and while dead without the death camera. */
int eagl_chars_avatar_camera(float M[16], float vb) {
    if (!g_av.on || !g_av.tp || !g_av.spawned || g_av.sync) {
        g_av.tpv.have = 0;
        return 0;
    }
    if (!eagl_chars_player_alive()) {
        g_av.tpv.have = 0;
        if (!g_av.dc.on || !g_av.dc.have) return 0;
        memcpy(M, g_av.dc.M, 64);
        return 1;
    }
    if ((eagl_chars_player_flags() & 0x10000400u) || eagl_chars_player_zoomed()) {
        g_av.tpv.have = 0;
        return 0;
    }
    av_tp_view(M, vb);
    return 1;
}

static void av_node_world(const float feet[3], float yaw_deg, float M[16]) {
    float y = yaw_deg * (float)M_PI / 180.0f, c = cosf(y), s = sinf(y);
    float W[16] = { c, s, 0, 0, -s, c, 0, 0, 0, 0, 1, 0, feet[0], feet[1], feet[2], 1 };
    memcpy(M, W, 64);
}
/* the respawn (avatar, from the spawn): the current body (a corpse after a death) loses its
 * owner's-viewport restriction (+0xd9d = 0xff, +0xd98 bits 0 / 1 cleared) and keeps its pose and fade, the other one
 * becomes current and shown, its idle ("MultiplayerAvatarIdle<class>:<posture>", base,
 * no completion) after (the layers' state), state 2, +0xa94 = 1, the
 * body's (its first update), the weapons forgotten and taken again, the power-up timers, +0x138
 * / +0x2e9 / the AdrenalineMP bit cleared, +0x13c = 1, +0x140 = 0, +0x144 = 0.5; then the spawn's: +0x150 =
 * the player node's world, the body placed there. (The player's +0x240 bit 27 set
 * and bit 11 cleared here are the controller's: GERA's spawn leaves them to the player's own code.) */
static void av_respawn(const float feet[3], float yaw_deg) {
    if (!g_av.on) return;
    /* (the body left behind keeps its corpse and its fade: only takes it off its owner's viewport restriction,
     * +0xd9d = 0xff, +0xd98 bits 0 / 1 cleared: from then on every viewport draws it) */
    /* the current (old) body's guns off (+0x2f8 / +0x2fc) */
    if (g_av.spawned) {
        if (g_av.wr) av_gun_detach(&g_av.body[g_av.cur], 0);
        if (g_av.wl) av_gun_detach(&g_av.body[g_av.cur], 1);
    }
    g_av.cur = g_av.spawned ? (g_av.cur + 1) % 2 : 0;
    g_av.spawned = 1;
    AvBody *b = &g_av.body[g_av.cur];
    b->shown = 1;
    b->e98 = 2;
    b->fade.mode = 0;
    /* (the idle's class is the one the weapons gave before they are taken again: "Melee" at the first spawn) */
    char r[96];
    snprintf(r, sizeof(r), "MultiplayerAvatarIdle%s:%s", av_class(), av_posture());
    for (int i = 0; i < 4; i++) {
        b->lay[i].on = 0;
        b->lay[i].w = 0;
        track_free(b->lay[i].t);
        b->lay[i].t = NULL;
    }
    av_body_play(b, r, -1, 0, 0.0f);
    b->st = 2;
    b->rate = 1.0f;
    av_body_step(b, 60.0f / 59.94f); /* the first update, 60 v-blanks */
    av_body_completions(b);
    g_av.wr = g_av.wl = NULL;
    av_weapons();
    g_av.pw_flags = 0;
    g_av.stunned = 0;
    g_av.rate_s = 1.0f;
    g_av.speed_s = 0.0f;
    g_av.dir_s = 0.5f;
    av_node_world(feet, yaw_deg, g_av.M1);
    memcpy(b->M, g_av.M1, 64);
    av_body_fade(b, 0);
    logf_("avatar: (re)spawn: body %d current, %s", g_av.cur, r);
}

/* the spawn (the avatar's), with the player at its start; speeds: PlayerTuning's run
 * forward / backward / strafe and crouch forward / backward / strafe speeds (the node update's divisors) */
void eagl_chars_avatar_spawn(const float feet[3], float yaw_deg, const float speeds[6]) {
    if (!g_av.on) return;
    memcpy(g_av.speeds, speeds, sizeof(g_av.speeds));
    g_av.dc.on = 0; /* (camera re-attach: +0x1218 cleared) */
    if (!av_live()) {
        av_node_world(feet, yaw_deg, g_av.M1);
        return;
    } /* (dormant: the spawn waits for av_resync) */
    g_av.sync = 0;
    av_respawn(feet, yaw_deg);
}
/* the avatar node's first pass (the node is the scene root's last child from the spawn on: after
 * the player and the soldiers). dt in seconds (the engine's v-blanks / 59.94 as the other components). */
/* GERA: the first step after the debug menu turns a dormant avatar on: as a level restart and the spawn, with the
 * player's node where it stands (M1, kept by eagl_chars_avatar_post / the spawn while dormant) and no displacement */
static void av_resync(void) {
    float M[16];
    memcpy(M, g_av.M1, 64);
    av_restart();
    av_respawn(&M[12], atan2f(-M[4], M[5]) * 180.0f / (float)M_PI);
    memcpy(g_av.M2, g_av.M1, 64);
    g_av.sync = 0;
    logf_("avatar: turned on in the debug menu: respawned at the player");
}
static void av_step(float dt) {
    if (!av_live()) return; /* (dormant: no node pass) */
    if (g_av.sync) av_resync();
    if (!g_av.spawned) return;
    AvBody *b = &g_av.body[g_av.cur];
    int changed = av_weapons();
    /* the displacement since the placement before (node: +0x180 - +0x1c0), negated (x87 fchs) */
    float nd[3] = { 0.0f - (g_av.M1[12] - g_av.M2[12]), 0.0f - (g_av.M1[13] - g_av.M2[13]),
                    0.0f - (g_av.M1[14] - g_av.M2[14]) };
    /* its length (x87: z z + y y + x x) and the forward / right rows normalised (x87 lengths x x + z z + y y; 1 / len
     * in SSE), the previous forward too */
    float dl = (float)sqrt(((double)nd[2] * nd[2] + (double)nd[1] * nd[1]) + (double)nd[0] * nd[0]);
    float fw[3] = { g_av.M1[4], g_av.M1[5], g_av.M1[6] }, rt[3] = { g_av.M1[0], g_av.M1[1], g_av.M1[2] };
    float pf[3] = { g_av.M2[4], g_av.M2[5], g_av.M2[6] };
    float *V[3] = { fw, rt, pf };
    for (int k = 0; k < 3; k++) {
        float *v = V[k];
        float l = (float)sqrt(((double)v[0] * v[0] + (double)v[2] * v[2]) + (double)v[1] * v[1]);
        if (l != 0.0f) {
            float r = 1.0f / l;
            v[0] = r * v[0];
            v[1] = v[1] * r;
            v[2] = v[2] * r;
        }
    }
    /* TurnType (+0x10c): turning faster than 0.001: 0 when the previous forward leans to the right, else 1 */
    if (0.001f < fabsf(g_av.turn_speed))
        g_av.turn_type = (pf[0] * rt[0] + pf[1] * rt[1] + pf[2] * rt[2]) > 0.0f ? 0.0f : 1.0f;
    float lat = rt[0] * nd[0] + rt[1] * nd[1] + rt[2] * nd[2];
    float fwd = 0.0f - (fw[0] * nd[0] + fw[1] * nd[1] + fw[2] * nd[2]);
    int crouched = (g_ph.flags & 1u) != 0;
    g_av.dt = dt;
    /* PlayerMoveSpeed (+0x108): |lateral| / (strafe speed x 1/60 x dt) (x87) + the forward / backward part over its
     * speed (SSE), clamped to [0, 1]; the crouch speeds when crouched (PlayerTuning +0x24 / +0x1c / +0x20) */
    const float c60 = 0.01666666753590107f;
    float dtv = dt * 59.94f; /* (the engine's step is in v-blanks) */
    const float *sp = g_av.speeds;
    float ss = crouched ? sp[5] : sp[2], sf = crouched ? sp[3] : sp[0], sb = crouched ? sp[4] : sp[1];
    float s = (float)(fabs((double)lat) / (((double)ss * c60) * dtv));
    if (fwd > 0.0f)
        s = fwd / (sf * c60 * dtv) + s;
    else
        s = (0.0f - fwd) / (sb * c60 * dtv) + s;
    if (s > 1.0f)
        s = 1.0f;
    else if (0.0f > s)
        s = 0.0f;
    if (!(dtv > 0.0f) || !isfinite(s)) s = 0.0f; /* (GERA: a zero step) */
    g_av.move_speed = s;
    /* the locomotion state (body +0xe90): not dead, not stunned (+0x2e9), the player not in bit 21 (DeadState) */
    int st0 = b->st;
    float anim = 1.0f;
    if (st0 != 4 && !g_av.stunned && !(g_ph.flags & (1u << 21))) {
        if (st0 == 2 || st0 == 3) {
            if (s >= 0.08f)
                b->st = 1;
            else if (st0 == 3) {
                if (fabsf(g_av.turn_speed) <= 0.001f) b->st = 2;
            } else if (st0 == 2 && fabsf(g_av.turn_speed) > 0.0f)
                b->st = 3;
        } else if (0.05f > s)
            b->st = 0.001f < fabsf(g_av.turn_speed) ? 3 : 2;
        if (st0 != b->st || g_av.crouch_last != (uint8_t)crouched || changed) {
            char r[128];
            if (b->st == 1)
                snprintf(r, sizeof(r), "MultiplayerAvatarLocomotion%s:Move%s", av_class(), av_posture());
            else if (b->st == 3)
                snprintf(r, sizeof(r), "MultiplayerAvatarLocomotion%s:Turn%s", av_class(), av_posture());
            else
                snprintf(r, sizeof(r), "MultiplayerAvatarIdle%s:%s", av_class(), av_posture());
            av_body_play(b, r, 0, 1, 0.0f);
            g_av.crouch_last = (uint8_t)crouched;
        }
        if (st0 == 1 && 0.25f > s) anim = s / 0.25f;
    }
    /* the turbo option (game flags +0x248 bit 0x400: mp_turbo_speed) / the speed power-up (+0x1d8 bit 0): multiplayer
     */
    /* the smoothing: +0x140 (the speed: PlayerMoveSpeed), +0x13c (the rate: the body's +0xfc) */
    s = (1.0f - 0.3f) * g_av.speed_s + 0.3f * s;
    g_av.move_speed = s;
    g_av.speed_s = s;
    g_av.rate_s = (1.0f - 0.3f) * g_av.rate_s + 0.3f * anim;
    b->rate = g_av.rate_s;
    /* the direction (+0x144 smoothed, PlayerMoveDir +0x100, MoveType +0x110): moving more than 0.01 */
    if (dl > 0.01f) {
        float r = 1.0f / dl;
        float u[3] = { 0.0f - nd[0] * r, 0.0f - nd[1] * r, 0.0f - nd[2] * r };
        float d = (fw[0] * u[0] + fw[1] * u[1] + fw[2] * u[2]) * 0.25f + 0.25f;
        d = d * 0.3f + (1.0f - 0.3f) * g_av.dir_s;
        g_av.dir_s = d;
        /* (the row as stored, not normalised) */
        float side = g_av.M1[0] * u[0] + g_av.M1[1] * u[1] + g_av.M1[2] * u[2];
        g_av.move_dir = side > 0.0f ? 1.0f - d : d;
        g_av.move_type = (0.0625f > g_av.move_dir || g_av.move_dir > 0.9375f) ? 1.0f : 0.0f;
    } else {
        g_av.move_dir = 0.5f;
        g_av.move_type = 0.0f;
    }
    memcpy(g_av.M2, g_av.M1, 64); /* +0x190 = +0x150 */
    /* the bodies' and their children, then the current one's (the irradiance's) */
    for (int k = 0; k < 2; k++) {
        AvBody *bk = &g_av.body[k];
        av_body_step(bk, dt);
        av_body_completions(bk);
    }
    eagl_irr_update(&b->irr, dt * 59.94f);
    eagl_irr_track(&g_irrv, &b->irr, &b->M[12]);
#ifdef GERA_LOG
    { /* (logging builds) the avatar's state every 30 steps and on a state change */
        static int n, last_st = -1;
        if (++n >= 30 || b->st != last_st) {
            n = 0;
            last_st = b->st;
            char ly[96] = "";
            for (int i = 0; i < 4; i++)
                if (b->lay[i].t && b->lay[i].w > 0.0f) {
                    size_t l = strlen(ly);
                    snprintf(ly + l, sizeof(ly) - l, " L%d %.2f", i, b->lay[i].w);
                }
            logf_(
                "avatar: at (%.2f %.2f %.2f) state %d, speed %.3f, dir %.3f (move type %.0f), turn %.4f (type %.0f), rate %.3f, %s%s",
                g_av.M1[12], g_av.M1[13], g_av.M1[14], b->st, g_av.move_speed, g_av.move_dir, g_av.move_type,
                g_av.turn_speed, g_av.turn_type, b->rate, b->ref, ly);
        }
    }
#endif
}
/* the node's second pass, after the player's: +0x150 = the player node's world, the
 * current body placed there, the bodies' (their skin matrices here) */
void eagl_chars_avatar_post(const float feet[3], float yaw_deg, const float speeds[6]) {
    if (!g_av.on) return;
    memcpy(g_av.speeds, speeds, sizeof(g_av.speeds));
    if (!g_av.spawned && !g_av.sync) return;
    av_node_world(feet, yaw_deg, g_av.M1);
    if (!g_av.spawned) return;
    memcpy(g_av.body[g_av.cur].M, g_av.M1, 64);
    if (av_mode() == AV_OFF) return; /* (not drawn: no skinning either) */
    const CharType *c = &g_ct[g_av.ct];
    for (int k = 0; k < 2; k++) {
        AvBody *b = &g_av.body[k];
        if (!b->shown) continue;
        eagl_skel_fk(&c->skel, b->pose, b->Wm);
        eagl_skin_matrices((const float (*)[16])c->ib, (const float (*)[16])b->Wm, c->skel.n, b->S);
        skin_upload(&c->body[0], &b->inst[0], (const float (*)[16])b->S, c->skel.n);
        skin_upload(&c->head[0], &b->inst[1], (const float (*)[16])b->S, c->skel.n);
    }
}
/* the player's own view (GERA: drawn there for testing; the original hides it in its owner's viewport) */
static void av_draw(const EaglCharView *v) {
    if (!g_av.on || !g_av.spawned || av_mode() == AV_OFF) return;
    const CharType *c = &g_ct[g_av.ct];
    for (int k = 0; k < 2; k++) {
        AvBody *b = &g_av.body[k];
        if (!b->shown) continue;
        float irr[10][4], a = av_body_alpha(b);
        eagl_irr_expand(eagl_irr_sample(&g_irrv, &b->irr, &b->M[12]), irr);
        eagl_lights_sh(g_lights, &b->M[12], a, irr);
        irr_amb(irr, &b->M[12], v->eye);
        draw_skin(&c->body[0], &b->inst[0], b->M, v->P, v->V, v, 1, irr, a);
        if (av_mode() == AV_FULL) draw_skin(&c->head[0], &b->inst[1], b->M, v->P, v->V, v, 1, irr, a);
    }
}

/* ---- the data: AV_MAP's level.viv and anim.bnk, read while the campaign level loads (eagl_chars_init) */
static void av_mask(const EaglSkel *sk, uint8_t *m, const char *const *names, int n) {
    for (int i = 0; i < n; i++) {
        int j = eagl_skel_find(sk, names[i]);
        if (j >= 0) m[j] = 1;
    }
}
/* each PLAYERWEAPON's gun logic mesh (with NPCWeapon 0: the PLAYERWEAPON whose ObjectName is the tuning's
 * key gives staticMesh, its mesh entry +0x14 -> the gun logic's +0xf4), the inverses of its HoldPoint
 * locators A 0x4c83c769 (JO_object_R) / B 0xd58a96d3 (JO_object_L) and its muzzle locator 0xe6e804d5. In multiplayer
 * the avatar holds the MP maps' weapons: their tunings' WeaponCRPFile is
 * Player<X>MP.crp, whose PLAYERWEAPON's staticMesh is NpcWpn_<X>MP.msh (or the campaign's NpcWpn_AssaultRifle.msh /
 * NpcWpn_Grenade.msh). Those models differ from the campaign's: they are placed
 * differently in their own space (the Shotgun's 0.15 m along x), their HoldPoints A and B have the same rotation, and
 * the grips are where the avatar's hands hold them. So a campaign weapon Player<X> takes AV_MAP's Player<X>MP model, or
 * its Player<X> one (PlayerGoldenGunMP), as the original's avatar would hold it, and that model's locators as they are.
 * GERA, for the campaign weapons no MP map has: the MP version of its campaign model, NpcWpn_<Y>MP.msh, when AV_MAP has
 * one (PlayerWaltherNoLogo: WP99, WeldingTorchMMG: P90); the rest (PlayerSniperDSR1, PlayerOvercharger) keep the
 * campaign model, both hands at its HoldPoint B, as every MP model has A = B. Without AV_MAP's symbols.rtc no MP model
 * can be built: every weapon then takes that fallback */
static int av_mp_index(const char *name) {
    for (int k = 0; k < g_av.nmpm; k++)
        if (!strcmp(g_av.mpm[k], name)) return k;
    if (g_av.nmpm == (int)(sizeof(g_av.mpm) / sizeof(g_av.mpm[0]))) return -1;
    snprintf(g_av.mpm[g_av.nmpm], sizeof(g_av.mpm[0]), "%s", name);
    return g_av.nmpm++;
}
static int av_locators(const Viv *v, const char *mesh, float L[3][16], int ok[3]) { /* A, B, muzzle */
    static const uint32_t HASH[3] = { 0x4c83c769u, 0xd58a96d3u, 0xe6e804d5u };
    ok[0] = ok[1] = ok[2] = 0;
    const VivEntry *ve = v ? viv_find(v, mesh) : NULL;
    uint8_t *mb = ve ? viv_read(v, ve) : NULL;
    if (mb && ve->size >= 0x50 && rd32(mb) == 0x12) {
        uint32_t cnt = rd32(mb + 0x30);
        for (uint32_t k = 0; k < cnt && 0x50 + 0x50 * k + 0x44 <= ve->size; k++) {
            uint32_t hh = rd32(mb + 0x50 + 0x50 * k + 0x40);
            /* the first */
            for (int q = 0; q < 3; q++)
                if (hh == HASH[q] && !ok[q]) {
                    memcpy(L[q], mb + 0x50 + 0x50 * k, 64);
                    ok[q] = 1;
                }
        }
    }
    free(mb);
    return ve != NULL;
}
static void av_gdefs(const Viv *mv, const Lfc *ml, int have_rtc) {
    free(g_av.gdef);
    g_av.gdef = NULL;
    g_av.nmpm = 0;
    if (g_npwd <= 0) return;
    g_av.gdef = calloc((size_t)g_npwd, sizeof(*g_av.gdef));
    if (!g_av.gdef) return;
    int base = g_nnwd + pk_ndefs() + g_nshd;   /* (the MP models follow the shells among the gun meshes) */
    char *mpname = calloc((size_t)g_npwd, 48); /* per definition: its MP model ("" none) */
    if (!mpname) {
        free(g_av.gdef);
        g_av.gdef = NULL;
        return;
    }
    uint32_t n = rd32(ml->d + 8), tab = rd32(ml->d + 12), cpw = eagl_crc32("PLAYERWEAPON");
    for (int i = 0; have_rtc && i < g_npwd; i++) { /* Player<X>MP, else Player<X>, among AV_MAP's PLAYERWEAPONs */
        const PwDef *d = &g_pwd[i];
        const BpdObject *tu = d->ok ? tuning_find(d->otype) : NULL;
        const char *crp = tu ? bpd_str(tu, "WeaponCRPFile") : NULL;
        if (!crp) continue;
        const char *s = strrchr(crp, '\\'), *t = strrchr(crp, '/');
        if (t && (!s || t > s)) s = t;
        s = s ? s + 1 : crp;
        char nm[96];
        snprintf(nm, sizeof(nm), "%s", s);
        char *dot = strrchr(nm, '.');
        if (dot) *dot = 0;
        char nmp[100];
        snprintf(nmp, sizeof(nmp), "%sMP", nm);
        uint32_t key[2] = { eagl_crc32(nmp), eagl_crc32(nm) };
        for (int q = 0; q < 2 && !mpname[48 * i]; q++)
            for (uint32_t r = 0; r < n; r++) {
                if (rd32(ml->d + tab + 12 * r) != cpw) continue;
                const uint8_t *o = lfc_rec(ml, (int)r, "ObjectName");
                if (!o || rd32(o + 12) != key[q]) continue;
                const char *m = lfc_str(ml, (int)r, "staticMesh", 0);
                if (m && m[0] && viv_find(mv, m)) snprintf(mpname + 48 * i, 48, "%s", m);
                break;
            }
    }
    /* (GERA) no such weapon: the MP version of its campaign model */
    for (int i = 0; have_rtc && i < g_npwd; i++) {
        int pd = g_pwd[i].ok ? pk_def_find(g_pwd[i].otype) : -1;
        if (mpname[48 * i] || pd < 0 || !pk_mesh(pd)[0]) continue;
        char m[64];
        snprintf(m, sizeof(m), "%s", pk_mesh(pd));
        char *dot = strrchr(m, '.');
        if (!dot || strcasecmp(dot, ".msh")) continue;
        snprintf(dot, sizeof(m) - (size_t)(dot - m), "MP.msh");
        size_t ml = strlen(m);
        if (ml < 48 && viv_find(mv, m)) memcpy(mpname + 48 * i, m, ml + 1); /* (a longer name is not looked up) */
    }
    int nm = 0, nmp = 0;
    for (int i = 0; i < g_npwd; i++) {
        g_av.gdef[i].mesh = -1;
        const PwDef *d = &g_pwd[i];
        int pd = d->ok ? pk_def_find(d->otype) : -1;
        if (pd < 0 || !pk_mesh(pd)[0]) continue;
        float L[3][16];
        int ok[3];
        const char *src = pk_mesh(pd);
        if (mpname[48 * i]) { /* the MP model, its locators as they are */
            int k = av_mp_index(mpname + 48 * i);
            if (k < 0) continue;
            g_av.gdef[i].mesh = base + k;
            src = mpname + 48 * i;
            nmp++;
            av_locators(mv, src, L, ok);
        } else { /* (GERA) the campaign model, both hands at HoldPoint B */
            g_av.gdef[i].mesh = g_nnwd + pd;
            av_locators(g_lv, src, L, ok);
            if (ok[1]) {
                memcpy(L[0], L[1], 64);
                ok[0] = 1;
            }
        }
        for (int h = 0; h < 2; h++)
            if ((g_av.gdef[i].ok[h] = ok[h])) m4inv(L[h], g_av.gdef[i].Hi[h]);
        if ((g_av.gdef[i].muz_ok = ok[2])) memcpy(g_av.gdef[i].muz, L[2], 64);
        nm++;
        logf_("avatar: gun %s: %s %s, hold points R %s L %s, muzzle %s", d->folder,
              mpname[48 * i] ? "MP model" : "campaign model (B in both hands)", src, ok[0] ? "ok" : "MISSING",
              ok[1] ? "ok" : "MISSING", ok[2] ? "ok" : "none");
    }
    free(mpname);
    logf_("avatar: %d of %d player weapons have a gun mesh, %d of them MP models (%d meshes from " AV_MAP ")%s", nm,
          g_npwd, nmp, g_av.nmpm, have_rtc ? "" : "; no " AV_MAP " symbols.rtc on the card: campaign models only");
}
/* (eagl_char.c) the MP models among the gun meshes (main.c builds them from AV_MAP's archive) */
static int av_mp_mesh_count(void) {
    return g_av.nmpm;
}
static const char *av_mp_mesh(int k) {
    return k >= 0 && k < g_av.nmpm ? g_av.mpm[k] : "";
}
int eagl_chars_avatar_mp_archive(char *viv, size_t nv, char *rtc, size_t nr) {
    if (!g_av.on || !g_av.nmpm) return 0; /* (no avatar: its models are not built) */
    snprintf(viv, nv, "%s", g_av.mp_viv);
    snprintf(rtc, nr, "%s", g_av.mp_rtc);
    return 1;
}
/* MPProperties' death camera tunings ("deathCamStartOffsetZ" .. "deathCamFarMaxSpeed" into +0x98 .. +0xc0).
 * Every multiplayer map checked (2_1, 2_7, 2_46) has the same values; those are the fallbacks when a field is missing.
 */
static void av_dc_tune(const Bpd *mb, const BpdObject *mp) {
    static const struct {
        const char *name;
        size_t off;
        float def;
    } F[] = {
        { "deathCamStartOffsetZ", offsetof(AvDcTune, off_z), 0.0f },
        { "deathCamStartDistance", offsetof(AvDcTune, dist0), 4.0f },
        { "deathCamInitialCameraSpeed", offsetof(AvDcTune, speed0), 0.1f },
        { "deathCamDeceleration", offsetof(AvDcTune, decel), 0.95f },
        { "deathCamRotationSpeed", offsetof(AvDcTune, rot), 0.04f },
        { "deathCamPlayerViewOffsetZ", offsetof(AvDcTune, view_z), 0.25f },
        { "deathCamCollisionDodgeSpeedZ", offsetof(AvDcTune, dodge_z), 0.005f },
        { "deathCamCollisionDeceleratation", offsetof(AvDcTune, coll_decel), 0.3f }, /* (the data's spelling) */
        { "deathCamFarThresholdDistance", offsetof(AvDcTune, far_thr), 0.5f },
        { "deathCamFarSpeed", offsetof(AvDcTune, far_speed), 0.001f },
        { "deathCamFarMaxSpeed", offsetof(AvDcTune, far_max), 0.1f },
    };
    int missing = 0;
    for (size_t i = 0; i < sizeof(F) / sizeof(F[0]); i++) {
        uint32_t t = 0;
        const void *f = mp ? bpd_field_typed(mb, mp, F[i].name, &t) : NULL;
        float v = F[i].def;
        if (f)
            memcpy(&v, f, 4);
        else
            missing++;
        memcpy((char *)&g_av.dct + F[i].off, &v, 4);
    }
    logf_("avatar: death camera tunings (start z %.3f, distance %.3f, speed %.3f x %.3f, rotation %.3f, view z %.3f, "
          "dodge z %.4f, collision deceleration %.3f, far %.3f / %.4f / %.3f)%s",
          g_av.dct.off_z, g_av.dct.dist0, g_av.dct.speed0, g_av.dct.decel, g_av.dct.rot, g_av.dct.view_z,
          g_av.dct.dodge_z, g_av.dct.coll_decel, g_av.dct.far_thr, g_av.dct.far_speed, g_av.dct.far_max,
          missing ? "; some missing: defaults used" : "");
}
static void av_load(const char *bank_path) {
    memset(&g_av.body, 0, sizeof(g_av.body));
    g_av.on = 0;
    g_av.spawned = 0;
    g_av.cur = 0;
    /* DATA_ROOT from the level's bank path (".../DATA/<m>/<m_l>/anim.bnk") */
    const char *d = bank_path ? strstr(bank_path, "DATA/") : NULL;
    if (!d) {
        logf_("avatar: no DATA root in %s", bank_path ? bank_path : "(none)");
        return;
    }
    char root[160];
    snprintf(root, sizeof(root), "%.*s", (int)(d - bank_path), bank_path);
    char lvp[200], bkp[200];
    snprintf(lvp, sizeof(lvp), "%sDATA/" AV_MAP "/level.viv", root);
    snprintf(bkp, sizeof(bkp), "%sDATA/" AV_MAP "/anim.bnk", root);
    snprintf(g_av.mp_viv, sizeof(g_av.mp_viv), "%s", lvp);
    snprintf(g_av.mp_rtc, sizeof(g_av.mp_rtc), "%sDATA/" AV_MAP "/symbols.rtc", root);
    Viv mv;
    memset(&mv, 0, sizeof(mv));
    if (viv_open(&mv, lvp)) {
        logf_("avatar: %s not on the card: no avatar (copy the map's level.viv and anim.bnk there)", lvp);
        return;
    }
    const Viv *keep_lv = g_lv;
    g_av.mrand = 0x1234567u;
    g_av.nmuz = 0;
    const VivEntry *le = viv_find(&mv, "levelfile.lfc");
    uint8_t *lfcb = le ? viv_read(&mv, le) : NULL;
    /* MPProperties' MPSkin0 ("MPSkin%i" strings, their CRCs the character types; slot 0: goldeneye_mp) */
    char skin[64] = "goldeneye_mp";
    {
        const VivEntry *be = NULL;
        for (uint32_t i = 0; i < mv.count; i++) {
            size_t l = strlen(mv.entries[i].name);
            if (l > 6 && !strcmp(mv.entries[i].name + l - 6, "_P.bpd")) {
                be = &mv.entries[i];
                break;
            }
        }
        uint8_t *bb = be ? viv_read(&mv, be) : NULL;
        Bpd mb;
        memset(&mb, 0, sizeof(mb));
        if (bb && !bpd_load(&mb, bb, be->size)) {
            const BpdObject *mp = NULL;
            for (uint32_t i = 0; i < mb.nobj; i++)
                if (!strcmp(mb.obj[i].cls, "MPProperties")) {
                    mp = &mb.obj[i];
                    break;
                }
            uint32_t t = 0;
            const void *f = mp ? bpd_field_typed(&mb, mp, "MPSkin0", &t) : NULL;
            uint32_t si = 0;
            if (f) memcpy(&si, f, 4);
            if (f && si && si < mb.nstr) snprintf(skin, sizeof(skin), "%s", mb.strs[si]);
            logf_("avatar: MPProperties %s: MPSkin0 %s", mp ? mp->name : "missing", skin);
            av_dc_tune(&mb, mp);
            bpd_free(&mb);
        } else if (bb)
            bpd_free(&mb); /* (bpd_load keeps the buffer even when it fails) */
    }
    if (!lfcb) {
        logf_("avatar: %s has no levelfile.lfc", lvp);
        viv_close(&mv);
        return;
    }
    Lfc ml = { lfcb, le->size };
    {
        FILE *rf = fopen(g_av.mp_rtc, "rb");
        av_gdefs(&mv, &ml, rf != NULL); /* (g_lv is still the campaign level's archive here) */
        if (rf) fclose(rf);
    }
    g_lv = &mv;
    int ct = chartype(&ml, eagl_crc32(skin));
    /* the 36 MultiplayerAvatar*.aso, into the level's graph files (none of a campaign level has these names) */
    int na = 0;
    for (uint32_t i = 0; i < mv.count; i++) {
        const char *n = mv.entries[i].name;
        if (strncasecmp(n, "MultiplayerAvatar", 17)) continue;
        char ref[160];
        snprintf(ref, sizeof(ref), "%.*s", (int)(strlen(n) - 4), n);
        if (aso_file(ref)) na++;
    }
    g_lv = keep_lv;
    free(lfcb);
    viv_close(&mv);
    if (ct < 0) {
        logf_("avatar: character type %s not loaded", skin);
        return;
    }
    FILE *bf = fopen(bkp, "rb");
    if (bf) {
        setvbuf(bf, NULL, _IONBF, 0); /* whole file in one read, not 1 KB at a time; the same bytes */
        fseek(bf, 0, SEEK_END);
        uint32_t bs = (uint32_t)ftell(bf);
        fseek(bf, 0, SEEK_SET);
        g_av.bankbuf = malloc(bs);
        if (g_av.bankbuf && fread(g_av.bankbuf, 1, bs, bf) == bs && !eagl_bank_open(&g_av.bank, g_av.bankbuf, bs))
            g_av.have_bank = 1;
        fclose(bf);
    }
    if (!g_av.have_bank) {
        logf_("avatar: %s missing", bkp);
        free(g_av.bankbuf);
        g_av.bankbuf = NULL;
        return;
    }
    g_av.ct = ct;
    const EaglSkel *sk = &g_ct[ct].skel;
    int nj = (int)sk->n;
    /* the layers' joint sets on the body's skeleton
     */
    static const char *const LEGS[] = { "character_root", "JO_pelvis", "JO_hip_L",   "JO_hip_R",
                                        "JO_knee_L",      "JO_knee_R", "JO_ankle_L", "JO_ankle_R",
                                        "JO_ball_L",      "JO_ball_R", "JO_toe_L",   "JO_toe_R" };
    static const char *const ARM_L[] = { "JO_clavicleScapula_L",
                                         "JO_shoulder_L",
                                         "JO_uparm_L",
                                         "JO_elbow_L",
                                         "JO_loarm_L",
                                         "JO_wrist_L",
                                         "JO_object_L",
                                         "JO_rngA_L",
                                         "JO_rngB_L",
                                         "JO_pntA_L",
                                         "JO_pntB_L",
                                         "JO_thmA_L",
                                         "JO_thmB_L" };
    static const char *const ARM_R[] = { "JO_clavicleScapula_R",
                                         "JO_shoulder_R",
                                         "JO_uparm_R",
                                         "JO_elbow_R",
                                         "JO_loarm_R",
                                         "JO_wrist_R",
                                         "JO_object_R",
                                         "JO_rngA_R",
                                         "JO_rngB_R",
                                         "JO_pntA_R",
                                         "JO_pntB_R",
                                         "JO_thmA_R",
                                         "JO_thmB_R" };
    for (int i = 0; i < 4; i++) g_av.mask[i] = calloc(nj ? nj : 1, 1);
    av_mask(sk, g_av.mask[0], LEGS, (int)(sizeof(LEGS) / sizeof(LEGS[0])));
    for (int j = 0; j < nj; j++) g_av.mask[1][j] = !g_av.mask[0][j];
    av_mask(sk, g_av.mask[2], ARM_L, (int)(sizeof(ARM_L) / sizeof(ARM_L[0])));
    av_mask(sk, g_av.mask[3], ARM_R, (int)(sizeof(ARM_R) / sizeof(ARM_R[0])));
    for (int k = 0; k < 2; k++) { /* two bodies, both hidden */
        AvBody *b = &g_av.body[k];
        b->pose = calloc(nj ? nj : 1, sizeof(EaglJointPose));
        b->Wm = calloc(nj ? nj : 1, 64);
        b->S = calloc(nj ? nj : 1, 64);
        eagl_skel_rest(sk, b->pose);
        b->comp = -1;
        b->rate = 1.0f;
        b->e98 = 2;
        for (int i = 0; i < 4; i++) b->lay[i].comp = -1;
        eagl_irr_reset(&b->irr);
        for (int i = 0; i < 16; i++) b->M[i] = (i % 5) ? 0.0f : 1.0f;
    }
    for (int i = 0; i < 16; i++) g_av.M1[i] = g_av.M2[i] = (i % 5) ? 0.0f : 1.0f; /* the ctor's identities */
    g_av.move_dir = g_av.turn_speed = g_av.move_speed = g_av.turn_type = g_av.move_type = 0.0f;
    g_av.rate_s = 1.0f;
    g_av.speed_s = 0.0f;
    g_av.dir_s = 0.0f;
    g_av.pw_flags = 0;
    g_av.stunned = 0;
    g_av.crouch_last = 0;
    g_av.logged = 0;
    g_av.on = 1;
    logf_("avatar: %s from " AV_MAP ": type %s (%u joints, LOD1 body %s, head %s), %d graph files, bank %u bytes", lvp,
          skin, (unsigned)nj, g_ct[ct].body[0].ok ? "ok" : "MISSING", g_ct[ct].head[0].ok ? "ok" : "MISSING", na,
          (unsigned)g_av.bank.size);
}
/* GERA's in-place restart (stand-in) after a death: the original reloads the level there, which
 * makes the avatar node again (two hidden bodies, no weapons, the constructor's state), and its first spawn
 * then takes body 0 with the "Melee" idle (no weapons yet). GERA keeps the loaded avatar, so its state goes back to
 * av_load's end: without this the respawn's av_class read the previous life's right weapon, whose record
 * eagl_chars_restart has just cleared (def NULL: the crash in strncmp). The bodies' poses are left: the respawn's idle
 * replaces them with no blend (av_body_play(..., 0.0f)) and a 60 v-blank step before they are drawn. */
static void av_restart(void) {
    if (!g_av.on) return;
    /* (the camera's re-attach clears +0x1218) */
    g_av.dc.on = 0;
    g_av.tpv.have = 0;
    for (int k = 0; k < 2; k++) {
        AvBody *b = &g_av.body[k];
        av_gun_detach(b, 0);
        av_gun_detach(b, 1);
        track_free(b->cur);
        b->cur = NULL;
        for (int i = 0; i < 4; i++) {
            track_free(b->lay[i].t);
            b->lay[i].t = NULL;
            b->lay[i].on = 0;
            b->lay[i].w = 0;
            b->lay[i].comp = -1;
        }
        b->shown = 0;
        b->fade.mode = 0;
        b->comp = -1;
        b->rate = 1.0f;
        b->e98 = 2;
        eagl_irr_reset(&b->irr);
        for (int i = 0; i < 16; i++) b->M[i] = (i % 5) ? 0.0f : 1.0f;
    }
    g_av.wr = g_av.wl = NULL;
    memset(g_av_muzctx, 0, sizeof(g_av_muzctx)); /* (as av_free: a live muzzle copy's parent test then fails) */
    g_av.spawned = 0;
    g_av.cur = 0;
    for (int i = 0; i < 16; i++) g_av.M1[i] = g_av.M2[i] = (i % 5) ? 0.0f : 1.0f; /* the ctor's identities */
    g_av.move_dir = g_av.turn_speed = g_av.move_speed = g_av.turn_type = g_av.move_type = 0.0f;
    g_av.rate_s = 1.0f;
    g_av.speed_s = 0.0f;
    g_av.dir_s = 0.0f;
    g_av.pw_flags = 0;
    g_av.stunned = 0;
    g_av.crouch_last = 0;
    g_av.logged = 0;
}
static void av_free(void) {
    for (int k = 0; k < 2; k++) {
        AvBody *b = &g_av.body[k];
        track_free(b->cur);
        for (int i = 0; i < 4; i++) track_free(b->lay[i].t);
        free(b->pose);
        free(b->ltmp);
        free(b->Wm);
        free(b->S);
        skin_inst_free(&b->inst[0]);
        skin_inst_free(&b->inst[1]);
    }
    for (int i = 0; i < 4; i++) free(g_av.mask[i]);
    free(g_av.bankbuf);
    free(g_av.gdef);
    /* (the muzzle copies' links: a live copy then stays where it was) */
    memset(g_av_muzctx, 0, sizeof(g_av_muzctx));
    int mode = g_av.mode, tp = g_av.tp;
    memset(&g_av, 0, sizeof(g_av));
    /* (the debug menu's choices survive the level) */
    g_av.mode = mode;
    g_av.tp = tp;
}
