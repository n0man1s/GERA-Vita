/* skinjob_test: the soldiers' skin worker (port/src/anim/skinjob.c) against the stage run
 * on the calling thread, on every skinned mesh of the given levels.
 *
 * Frames of 1..64 "soldiers" (random body / head meshes, skeleton sizes, inverse binds and poses, one pose in 16 with a
 * NaN): each soldier's reference is skj_stage on this thread; then its request goes to skj_submit (refused: skj_stage
 * here, as eagl_char.c does) with its targets filled with a junk pattern and its joint matrices scribbled over right
 * after the queueing (as the next step's pose would); random main-thread work; skj_sync; the targets must equal the
 * reference byte for byte; then the targets are freed (ASan: nothing may write them after the sync). The worker sleeps
 * at random inside its jobs (0-2 ms, sometimes 5-20 ms: across frames), so every path runs: done by the worker, still
 * queued at the sync, in progress at the sync (abandoned), refused (no free slot / over the sizes), slots still held by
 * abandoned jobs. Every 150 frames a "level change" (skj_reset with other sizes). The paths' counts must all be > 0.
 * Negative controls: SKJ_BREAK=1 (the reference from a pose one ulp off), SKJ_BREAK=2 (the commit drops the head's
 * palette rows): both must report mismatches.
 * SKJ_HAND=1: the requests also name the fields that hold their targets (Sp / palp / offp: the sync hands the
 * worker's buffers over), skj_swap_off is switched at random every few frames, and before the full sync a random subset of
 * the soldiers is put in place alone (skj_sync_target, checked at once against the reference) along with targets that are
 * no request's (must change nothing); the targets are then read and freed through the fields (ASan: a buffer handed over
 * must be the slot's alone, and the slot's the soldier's). SKJ_BREAK=4: the hand-over of S forgets to give the slot the
 * target's buffer (it keeps its own, now shared): must report mismatches or ASan errors.
 *   gcc -O2 -g -ffp-contract=off -DSKJ_TEST_HOOK -fsanitize=thread -I port/src -o skjt tools/tests/skinjob_test.c \
 *       port/src/anim/skinjob.c port/src/anim/eagl_skin.c port/src/core/viv.c port/src/render/eagl_elf.c port/src/render/eagl_model.c port/src/render/eagl_cpt.c -lm -lpthread
 *   ./skjt <frames> <level dir>...   (the campaign's meshes; needs -no-pie: the loader's relocated pointers are 32-bit)
 * The sanitizer builds (-fsanitize=thread, or address,undefined; no -no-pie) can't load the meshes (their heaps are above
 * 4 GB): ./skjt <frames> synthetic  makes 60 random models instead (1-12 methods, 1-64 palette entries, runs of methods
 * sharing a palette, weights with zeros, bones up to 70). */
#include "anim/skinjob.h"
#include "core/viv.h"
#include <math.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static EaglSkinModel *g_m; static int g_nm;
static float (*g_ib)[16]; static int g_ibn;           /* the inverse binds: one set for the run (the game's are the
                                                       * character types', alive until skj_idle at the level's end) */
static int g_break;
static sem_t g_sem;
static int g_quit;                     /* (atomic) */
static __thread uint32_t rs = 1;
static uint32_t rnd32(void) { rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return rs; }
static uint32_t r32_main(void) { return rnd32(); }
static float rndf(void) { return ((rnd32() >> 8) / 16777216.0f) * 4.0f - 2.0f; }
static void spin_us(int us) { struct timespec a, b; clock_gettime(CLOCK_MONOTONIC, &a); do clock_gettime(CLOCK_MONOTONIC, &b); while ((b.tv_sec - a.tv_sec) * 1000000L + (b.tv_nsec - a.tv_nsec) / 1000 < us); }

int skj_test_hook(int where) {
    if (where == 20) return g_break == 4 ? 4 : 0;
    if (where >= 10) return (g_break == 2 && where == 11) ? 1 : (g_break == 3 && where == 12) ? 2 : 0;
    uint32_t r = rnd32() % 1000;                         /* (the worker thread's own generator) */
    if (r < 10) usleep(5000 + rnd32() % 15000);          /* preempted across frames */
    else if (r < 120) usleep(rnd32() % 2000);
    return 0;
}
static void kick(void) { int v = 0; sem_getvalue(&g_sem, &v); if (v < 1) sem_post(&g_sem); }
static void yield(void) { usleep(50); }
static void *worker(void *a) {
    (void)a; rs = 0x9e3779b9u;
    while (!__atomic_load_n(&g_quit, __ATOMIC_ACQUIRE)) { sem_wait(&g_sem); if (__atomic_load_n(&g_quit, __ATOMIC_ACQUIRE)) break; skj_work(); }
    return NULL;
}
static int maxbone(const EaglSkinModel *m) {
    int mb = 0;
    for (int r = 0; r < m->nrm_; r++) for (int i = 0; i < m->rm[r].npal; i++) for (int j = 0; j < 3; j++) if (m->rm[r].pb[i][j] > mb) mb = m->rm[r].pb[i][j];
    return mb;
}
typedef struct {
    SkjReq q; float (*W)[16], (*ib)[16];
    float (*S)[16], (*pal[SKJ_NMESH])[4]; uint32_t *off[SKJ_NMESH]; uint32_t rows[SKJ_NMESH];
    float (*rS)[16], (*rpal[SKJ_NMESH])[4]; uint32_t *roff[SKJ_NMESH];
    uint8_t done[SKJ_NMESH];
} Sol;
int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: skjt <frames> <level dir>...\n"); return 2; }
    const char *b = getenv("SKJ_BREAK"); g_break = b ? atoi(b) : 0;
    const char *hb = getenv("SKJ_HAND"); int hand = hb ? atoi(hb) : 0;
    long early_checked = 0, early_bad = 0, swap_frames = 0;
    int frames = atoi(argv[1]);
    if (!strcmp(argv[2], "synthetic")) {
        static uint8_t dummy[64];
        for (int i = 0; i < 60; i++) {
            EaglSkinModel m; memset(&m, 0, sizeof(m));
            m.nrm_ = 1 + (int)(rnd32() % 12); m.rm = calloc(m.nrm_, sizeof(EaglSkinRM));
            for (int r = 0; r < m.nrm_; r++) {
                EaglSkinRM *q = &m.rm[r];
                if (r && rnd32() % 3 == 0) { q->pal = m.rm[r - 1].pal; q->npal = m.rm[r - 1].npal; memcpy(q->pb, m.rm[r - 1].pb, sizeof q->pb); memcpy(q->pw, m.rm[r - 1].pw, sizeof q->pw); }
                else {
                    q->pal = dummy + (rnd32() % 64); q->npal = 1 + (int)(rnd32() % 64);
                    for (int e = 0; e < q->npal; e++) for (int j = 0; j < 3; j++) {
                        q->pb[e][j] = (uint8_t)(rnd32() % 70);
                        q->pw[e][j] = rnd32() % 4 ? rndf() : 0.0f;
                    }
                }
                q->fam = 0;
            }
            m.nvert = 1;
            g_m = realloc(g_m, (g_nm + 1) * sizeof(*g_m)); g_m[g_nm++] = m;
        }
    }
    for (int a = 2; a < argc && strcmp(argv[2], "synthetic"); a++) {
        char p[600]; snprintf(p, sizeof(p), "%s/level.viv", argv[a]);
        Viv v; if (viv_open(&v, p)) { fprintf(stderr, "%s: no level.viv\n", argv[a]); continue; }
        for (uint32_t ei = 0; ei < v.count; ei++) {
            const VivEntry *e = &v.entries[ei];
            size_t l = strlen(e->name);
            if (l < 7 || strcmp(e->name + l - 7, ".mesh.o")) continue;
            uint8_t *bf = viv_read(&v, e); if (!bf) continue;
            EaglSkinModel m; int rc = eagl_skin_load(&m, bf, e->size); free(bf);
            if (rc || m.nrm_ <= 0 || !m.nvert) { if (!rc) eagl_skin_free(&m); continue; }
            int fam = 0; for (int r = 0; r < m.nrm_; r++) if (m.rm[r].fam >= 0) fam = 1;
            if (!fam) { eagl_skin_free(&m); continue; }
            g_m = realloc(g_m, (g_nm + 1) * sizeof(*g_m)); g_m[g_nm++] = m;
        }
        viv_close(&v);
    }
    int maxnb = 0, maxnm = 0; uint32_t maxrows = 0; long nmeth = 0;
    for (int i = 0; i < g_nm; i++) {
        int nb = maxbone(&g_m[i]) + 1 + 8; if (nb > maxnb) maxnb = nb;
        uint32_t r = eagl_skin_palette_rows(&g_m[i]); if (r > maxrows) maxrows = r;
        if (g_m[i].nrm_ > maxnm) maxnm = g_m[i].nrm_;
        nmeth += g_m[i].nrm_;
    }
    g_ibn = maxnb + 16; g_ib = malloc(g_ibn * 64);
    for (int j = 0; j < g_ibn; j++) for (int k = 0; k < 16; k++) g_ib[j][k] = rndf();
    printf("meshes %d (%ld methods): largest skeleton used %d, palette rows %u, methods %d\n", g_nm, nmeth, maxnb, (unsigned)maxrows, maxnm);
    if (!g_nm) return 2;
    sem_init(&g_sem, 0, 0);
    pthread_t th; pthread_create(&th, NULL, worker, NULL);
    skj_set_hooks(kick, yield, NULL);
    skj_on = 1;
    rs = 12345;
    skj_reset();
    long sols = 0, bad = 0, bytes = 0, inline_ = 0, resets = 0, opt_done = 0, opt_left = 0, opt_bad = 0, opt_flag_bad = 0;
    for (int f = 0; f < frames; f++) {
        if (f && f % 150 == 0) {                         /* a level change: smaller sizes for a while, then all again */
            resets++;
            skj_reset();
        }
        int n = 1 + (int)(rnd32() % 64);
        Sol *S = calloc(n, sizeof(Sol));
        for (int i = 0; i < n; i++) {
            Sol *s = &S[i];
            const EaglSkinModel *m0 = &g_m[rnd32() % g_nm], *m1 = (rnd32() % 8) ? &g_m[rnd32() % g_nm] : NULL;
            int nb = maxbone(m0) + 1; if (m1 && maxbone(m1) + 1 > nb) nb = maxbone(m1) + 1;
            nb += (int)(rnd32() % 9) - 4; if (nb < 1) nb = 1;   /* (some bones past the skeleton: skipped, as the engine does) */
            s->W = malloc(nb * 64); s->S = malloc(nb * 64); s->rS = malloc(nb * 64);
            s->ib = g_ib + rnd32() % (g_ibn - nb + 1);  /* (a type's: not freed with the soldier) */
            for (int j = 0; j < nb; j++) for (int k = 0; k < 16; k++) s->W[j][k] = rndf();
            if (rnd32() % 16 == 0) s->W[rnd32() % nb][rnd32() % 16] = NAN;
            memset(s->S, 0xa5, nb * 64);
            /* and in half the soldiers the two optional meshes (the silhouette's LOD: the worker only) */
            int with_opt = (r32_main() & 1) != 0;
            const EaglSkinModel *mm[SKJ_NMESH] = { m0, m1, with_opt ? &g_m[rnd32() % g_nm] : NULL, with_opt && (rnd32() % 4) ? &g_m[rnd32() % g_nm] : NULL };
            memset(&s->q, 0, sizeof(s->q));
            s->q.ib = (const float (*)[16])s->ib; s->q.W = (const float (*)[16])s->W; s->q.nb = nb; s->q.S = s->S;
            SkjReq ref = s->q; ref.S = s->rS;
            if (hand) s->q.Sp = &s->S;
            for (int k = 0; k < SKJ_NMESH; k++) {
                if (!mm[k]) continue;
                if (k >= 2) {                            /* (an optional mesh may need bones past this skeleton: skipped, as ever) */
                    s->q.mesh[k].opt = 1; s->q.mesh[k].done = &s->done[k]; s->done[k] = 7;   /* (skj_submit must clear it) */
                }
                s->rows[k] = eagl_skin_palette_rows(mm[k]);
                s->pal[k] = malloc((s->rows[k] ? s->rows[k] : 1) * 16); s->off[k] = malloc(mm[k]->nrm_ * 4);
                s->rpal[k] = malloc((s->rows[k] ? s->rows[k] : 1) * 16); s->roff[k] = malloc(mm[k]->nrm_ * 4);
                memset(s->pal[k], 0xa5, s->rows[k] * 16); memset(s->off[k], 0xa5, mm[k]->nrm_ * 4);
                s->q.mesh[k].m = mm[k]; s->q.mesh[k].pal = s->pal[k]; s->q.mesh[k].off = s->off[k];
                if (hand) { s->q.mesh[k].palp = &s->pal[k]; s->q.mesh[k].offp = &s->off[k]; }
                ref.mesh[k].m = mm[k]; ref.mesh[k].pal = s->rpal[k]; ref.mesh[k].off = s->roff[k];
            }
            float keep = 0;
            if (g_break == 1) { keep = s->W[0][0]; s->W[0][0] = nextafterf(keep, INFINITY); }
            skj_stage(&ref);                             /* the reference: here (the required meshes) */
            for (int k = 2; k < SKJ_NMESH; k++) if (mm[k]) eagl_skin_palettes(mm[k], (const float (*)[16])s->rS, nb, s->rpal[k], s->roff[k]);
            if (g_break == 1) s->W[0][0] = keep;
            if (!skj_submit(&s->q)) { skj_stage(&s->q); inline_++; }
            for (int k = 2; k < SKJ_NMESH; k++) if (mm[k] && s->done[k] != 0) opt_flag_bad++;   /* (0 after the queueing) */
            for (int j = 0; j < nb; j++) for (int k = 0; k < 16; k++) s->W[j][k] = rndf();   /* the next pose */
            if (rnd32() % 4 == 0) spin_us(rnd32() % 300);
        }
        if (rnd32() % 3) spin_us(rnd32() % 3000);
        if (hand) {
            if (f % 7 == 0) { skj_swap_off = (r32_main() % 3) == 0; swap_frames += !skj_swap_off; }
            for (int i = 0; i < n; i++) {
                if (r32_main() % 3) continue;
                Sol *s = &S[i];
                skj_sync_target(s->S);                   /* (alone, before the others: as at a shadow caster's silhouette) */
                if (r32_main() % 2) skj_sync_target(s->S);   /* (again: its S is the slot's old buffer now, no request's) */
                {   static float junk[4]; skj_sync_target(junk); }   /* (no request's target) */
                int d = memcmp(s->S, s->rS, s->q.nb * 64) != 0;
                for (int k = 0; k < 2; k++) if (s->q.mesh[k].m)
                    d |= memcmp(s->pal[k], s->rpal[k], s->rows[k] * 16) || memcmp(s->off[k], s->roff[k], s->q.mesh[k].m->nrm_ * 4);
                early_checked++; early_bad += d;
                if (rnd32() % 4 == 0) spin_us(rnd32() % 200);
            }
        }
        skj_sync();
        for (int i = 0; i < n; i++) {
            Sol *s = &S[i];
            int d = memcmp(s->S, s->rS, s->q.nb * 64) != 0;
            for (int k = 0; k < 2; k++) if (s->q.mesh[k].m)
                d |= memcmp(s->pal[k], s->rpal[k], s->rows[k] * 16) || memcmp(s->off[k], s->roff[k], s->q.mesh[k].m->nrm_ * 4);
            for (int k = 2; k < SKJ_NMESH; k++) if (s->q.mesh[k].m) {
                int same = !memcmp(s->pal[k], s->rpal[k], s->rows[k] * 16) && !memcmp(s->off[k], s->roff[k], s->q.mesh[k].m->nrm_ * 4);
                if (s->done[k] == 1) { opt_done++; if (!same) opt_bad++; }
                else if (s->done[k] == 0) {              /* not made: the target must be untouched (the junk pattern) */
                    opt_left++;
                    for (uint32_t b = 0; b < s->rows[k] * 16; b++) if (((uint8_t *)s->pal[k])[b] != 0xa5) { opt_bad++; break; }
                } else opt_flag_bad++;
            }
            bad += d; sols++;
            bytes += s->q.nb * 64;
            for (int k = 0; k < 2; k++) if (s->q.mesh[k].m) bytes += s->rows[k] * 16 + s->q.mesh[k].m->nrm_ * 4;
            free(s->W); free(s->S); free(s->rS);
            for (int k = 0; k < SKJ_NMESH; k++) { free(s->pal[k]); free(s->off[k]); free(s->rpal[k]); free(s->roff[k]); }
        }
        free(S);
    }
    skj_free();
    if (!strcmp(argv[2], "synthetic")) for (int i = 0; i < g_nm; i++) free(g_m[i].rm);
    else for (int i = 0; i < g_nm; i++) eagl_skin_free(&g_m[i]);
    free(g_m); free(g_ib);
    __atomic_store_n(&g_quit, 1, __ATOMIC_RELEASE); sem_post(&g_sem); pthread_join(th, NULL);
    SkjStats k = skj_stats;
    printf("frames %d, soldiers %ld (%ld MB compared), level changes %ld: mismatching soldiers %ld\n", frames, sols, bytes >> 20, resets, bad);
    printf("paths: queued %llu, by the worker %llu, still queued at the sync %llu, in progress at the sync %llu, refused %llu "
           "(here: %ld), slots held by abandoned jobs %llu\n", (unsigned long long)k.queued, (unsigned long long)k.by_worker,
           (unsigned long long)k.main_queued, (unsigned long long)k.main_running, (unsigned long long)k.not_queued, inline_,
           (unsigned long long)k.slots_busy);
    if (hand) printf("hand-over: %llu buffers handed over, %llu copied (%ld frames of %d with it on); early syncs %llu, "
                     "soldiers checked right after their early sync %ld, mismatching %ld\n", (unsigned long long)k.handed,
                     (unsigned long long)k.copied, swap_frames * 7, frames, (unsigned long long)k.early, early_checked, early_bad);
    bad += early_bad;
    if (hand && (!k.handed || !k.copied || !k.early)) { printf("NOT every hand-over path ran\n"); bad++; }
    printf("optional meshes: %ld made by the worker (%ld differ from the reference), %ld left to the caller (target untouched), "
           "%ld wrong done flags (counted in the differing)\n", opt_done, opt_bad, opt_left, opt_flag_bad);
    bad += opt_bad + opt_flag_bad;
    int paths = k.by_worker && k.main_queued && k.main_running && k.not_queued && k.slots_busy && opt_done && opt_left;
    if (!paths) printf("NOT every path ran\n");
    return (bad || !paths) ? 1 : 0;
}
