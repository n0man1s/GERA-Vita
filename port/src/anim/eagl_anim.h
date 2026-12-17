/* EALA::Character animation as the engine runs it: anim.bnk channels, skeletons (.skel.o), the
 * AnimationBinding / Playback pair and .aso entry points. Original GERA code. */
#pragma once
#include <stdint.h>

typedef struct {
    float q[4], p[3];
} EaglJointPose; /* bone-local: quaternion (x y z w), translation */

typedef struct { /* anim.bnk: u16 count at +8, {hash, offset} from +0x0c */
    const uint8_t *b;
    uint32_t size, n;
} EaglAnimBank;
int eagl_bank_open(EaglAnimBank *k, const uint8_t *b, uint32_t size);
uint32_t eagl_bank_find(const EaglAnimBank *k, uint32_t hash); /* offset of an AnimationData, 0 if none */

typedef struct {
    /* default channels (rest pose) */
    uint32_t hash;
    int32_t parent;
    uint32_t rot, trans;
    float invbind[16];
    char name[48];
    /* (GERA) the default channels' classes, found once by eagl_skel_load (a joint made by hand, zeroed:
     * none, as the lookup gives for a skeleton with no data) */
    uint8_t rc, tc, tcc[3];
    uint32_t tcomp[3];
} EaglJoint;
typedef struct {
    const uint8_t *b;
    uint32_t size, n;
    EaglJoint *j;
    /* (GERA) the rest pose, made once by eagl_skel_load (its default channels are read-only), freed with j by
     * eagl_skel_free (a copy of the struct shares it, as it shares j); NULL: made at each eagl_skel_rest */
    EaglJointPose *rest;
} EaglSkel; /* b: the .skel.o, kept */
int eagl_skel_load(EaglSkel *s, const uint8_t *b, uint32_t size);
void eagl_skel_free(EaglSkel *s);
int eagl_skel_find(const EaglSkel *s, const char *name);
void eagl_skel_rest(const EaglSkel *s, EaglJointPose *pose);
/* forward kinematics: W[i] = local(pose[i]) x W[parent], 4x4 row-vector matrices */
void eagl_skel_fk(const EaglSkel *s, const EaglJointPose *pose, float (*W)[16]);
void eagl_skel_fk_over(const EaglSkel *s, const EaglJointPose *pose, float (*W)[16], const uint8_t *over);

/* rc / tc: the rotation / translation channel's class; tcomp / tcc: an F3Channel's three component channels and their
 * classes (GERA: found once by eagl_bind instead of by every sample; the data is read-only) */
typedef struct {
    const uint8_t *b;
    uint32_t size, rot, trans;
    uint8_t rc, tc, tcc[3];
    uint32_t tcomp[3];
} EaglChan;
/* (GERA) per joint of a binding, what its samples always give or last decoded (eagl_anim.c joint_sample) */
typedef struct EaglChanCache EaglChanCache;
/* (GERA) a binding's last sample time and, once a sample repeats it, that sample's pose (eagl_bind_sample) */
typedef struct EaglSampleMemo EaglSampleMemo;
typedef struct { /* AnimationBinding */
    const EaglAnimBank *k;
    const EaglSkel *s;
    uint32_t anim, keylist;
    float duration;
    EaglChan *ch;         /* per skeleton joint */
    EaglChanCache *cc;    /* per skeleton joint (NULL: none, every joint sampled) */
    EaglSampleMemo *memo; /* (NULL: none) */
} EaglBinding;
int eagl_bind(EaglBinding *b, const EaglAnimBank *k, uint32_t anim, const EaglSkel *s);
void eagl_bind_free(EaglBinding *b);
void eagl_bind_sample(const EaglBinding *b, float t, EaglJointPose *pose);
/* (GERA) o[j].q = quat_nlerp(t, a[j].q, b[j].q) for the nj joints (o may be a or b): the pose blends'
 * rotations, four joints at a time (vecmath.h quat_nlerp4) */
void eagl_pose_nlerp(float t, const EaglJointPose *a, const EaglJointPose *b, EaglJointPose *o, int nj);

typedef struct { /* Playback */
    EaglBinding bind;
    /* prev: the previous update's time (+0x58, every update, evaluated or not); ref_t: the time of the root reference
     * root_q / root_p (+0x60 / +0x78 / +0x6c, the last evaluate's) */
    float elapsed, time, prev, end, ref_t;
    int forever;
    float root_q[4], root_p[3];
    /* the AnimationOperation's timed events */
    const uint8_t *ev;
    int nev;
    /* +0xb0 / +0xb4 */
    float ev_last;
    int ev_fired;
} EaglPlayback;
/* A timed event: {u16 frame (1/30 s), u16 type, u32 value, 4 bytes}. Types the handler acts on for
 * objects: 0xcaf0 play the sound alias `value` on the owner, 0xcb25 user message `value` from the
 * owner, 0xcb26 group message `value`, 0xcb2f / 0xcb30 telegrams 0x79 / 0x7a; the 0xc8xx / 0xca82 ones drive
 * characters. */
typedef void (*EaglEventFn)(void *ctx, int type, uint32_t value);
void eagl_play_set_events(EaglPlayback *p, const uint8_t *ev, int nev);
/* fires the events passed since the last call (at the end of Advance) */
void eagl_play_events(EaglPlayback *p, EaglEventFn fn, void *ctx);
/* (GERA, 60 fps) 1 while the frame's step is under 2 v-blanks; the host sets it at
 * each play frame's start. 0 (every 30 fps frame) keeps behaviour exactly. */
extern int eagl_anim_short_steps;
int eagl_play_start(EaglPlayback *p, const EaglAnimBank *k, uint32_t anim, const EaglSkel *s, float start, int loops);
void eagl_play_stop(EaglPlayback *p);
int eagl_play_done(const EaglPlayback *p);
void eagl_play_advance(EaglPlayback *p, float dt);
/* the pose at the current time; the root joint (index 0) is replaced by its motion since the last evaluate */
void eagl_play_evaluate(EaglPlayback *p, EaglJointPose *pose);

/* .aso entry point, flattened: a single AnimationOperation or a SequenceOperator compound of
 * AnimationOperation / MessageOperation operands */
typedef struct {
    uint8_t message;
    uint32_t anim;
    int32_t lmin, lmax;
    float start;
    char msg[48];
    /* ev: into the .aso buffer */
    const uint8_t *ev;
    int nev;
} EaglAsoStep;
typedef struct {
    EaglAsoStep step[8];
    int n;
    int approx;
} EaglAsoEntry; /* approx: a rest-state choice was made */
int eagl_aso_entry(const uint8_t *b, uint32_t size, const char *name, EaglAsoEntry *e);

/* the Xbox CRT rand() (MSVC LCG; one state, process-wide) */
int eagl_crt_rand(void);
void eagl_crt_srand(uint32_t seed); /* srand: once, at the start-up */
uint32_t eagl_oaat(const char *s);  /* the engine's class-name hash */
#ifdef GERA_PROF
/* (profile builds) the soldiers' graph update split (eagl_gpf_on while eagl_char.c runs a soldier's graph):
 * 0 sampling us, 1 samples, 2 joints from the clip, 3 joints from the skeleton's defaults; 4 events us; 5 Lua
 * expressions us, 6 their count; 7 pose blends us, 8 blended joints; 9 MotionScale us, 10 its count; 11 playback starts
 * us (bind), 12 their count; 13 TransitionOperation instantiations us, 14 rest poses us, 15 their count; 16 timed
 * regions */
extern int eagl_gpf_on;
extern uint64_t eagl_gpf[20];
extern uint32_t eagl_anim_chk[2]; /* the sample cache's self-check: 0 samples re-made, 1 differing */
uint64_t eagl_gpf_now(void);
#define GPF_T(v) uint64_t v = eagl_gpf_on ? eagl_gpf_now() : 0
#define GPF_ADD(i, t0)                                                                                                 \
    do {                                                                                                               \
        if (eagl_gpf_on) {                                                                                             \
            eagl_gpf[i] += eagl_gpf_now() - (t0);                                                                      \
            eagl_gpf[16]++;                                                                                            \
        }                                                                                                              \
    } while (0)
#define GPF_N(i, k)                                                                                                    \
    do {                                                                                                               \
        if (eagl_gpf_on) eagl_gpf[i] += (k);                                                                           \
    } while (0)
#else
#define GPF_T(v)       ((void)0)
#define GPF_ADD(i, t0) ((void)0)
#define GPF_N(i, k)    ((void)0)
#endif
