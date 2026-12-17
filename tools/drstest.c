/* GERA: host test of the dynamic resolution controller (port/src/render/drs.c). Build:
 *   cc -O1 -g -Iport/src -o /tmp/drstest tools/drstest.c port/src/render/drs.c && /tmp/drstest
 * The GPU's frame time is modelled as fixed + per-pixel cost (the scene's), seen by the controller two frames late
 * (frames in flight), at the level that frame was drawn with. Checks: the levels reached, the number of changes (no
 * oscillation), the reaction time of a drop, and that a disabled controller stays at 0. */
#include "render/drs.h"
#include <stdio.h>
#include <stdlib.h>

static const double PIXN[DRS_LEVELS] = { 960.0 * 544.0, 720.0 * 408.0 };
static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* gpu(level) = fixed + fill x pixels / native pixels, in us; noise +- jit (deterministic LCG). The main thread's CPU
 * time a frame is cpu (0: the default 7 ms). A frame is presented late when the slower of the two is over the budget
 * (both pipeline, so either one alone sets the frame rate). */
static uint32_t rng = 12345;
static double noise(double jit) { rng = rng * 1103515245u + 12345u; return ((rng >> 8 & 0xffff) / 65535.0 * 2 - 1) * jit; }
typedef struct { double fixed, fill, jit; int frames; double cpu; } Phase;
typedef struct { int changes, drops, raises, last, maxl, first_drop_at, first_raise_at, frames_at[DRS_LEVELS], late; float ratio; } Run;

static Run run(int mode60, int enabled, const Phase *ph, int nph, int verbose) {
    DrsCtl c; drs_ctl_reset(&c);
    const DrsParams *pp = drs_params(mode60);
    Run r = { 0 }; r.first_drop_at = r.first_raise_at = -1;
    int lvl = 0, hist[4] = { -1, -1, -1, -1 }, lhist[4] = { 0 }; double ghist[4] = { 0 };
    int f = 0;
    for (int p = 0; p < nph; p++)
        for (int k = 0; k < ph[p].frames; k++, f++) {
            /* this frame drawn at lvl; its GPU time known 2 frames later */
            double g = ph[p].fixed + ph[p].fill * PIXN[lvl] / PIXN[0] + noise(ph[p].jit);
            double cpu = ph[p].cpu > 0 ? ph[p].cpu : 7000;
            int late = (g > cpu ? g : cpu) > pp->budget_us;
            r.late += late;
            hist[f % 4] = lvl; ghist[f % 4] = g; lhist[f % 4] = late;
            int sl = -1, sla = 0; uint32_t us = 0;
            if (f >= 2) { sl = hist[(f - 2) % 4]; us = (uint32_t)(ghist[(f - 2) % 4] > 0 ? ghist[(f - 2) % 4] : 0); sla = lhist[(f - 2) % 4]; }
            int n = drs_ctl_step(&c, enabled, mode60, (uint32_t)cpu, sl, us, sla);
            if (n != lvl) {
                r.changes++; if (n > lvl) r.drops++; else r.raises++;
                if (n > lvl && r.first_drop_at < 0) r.first_drop_at = f;
                if (n < lvl && r.first_raise_at < 0) r.first_raise_at = f;
                if (verbose) printf("  f%d: %d -> %d (sample %u us at %d%s; ratio %.2f)\n", f, lvl, n, us, sl, sla ? ", late" : "", c.ratio);
            }
            lvl = n; if (lvl > r.maxl) r.maxl = lvl;
            r.frames_at[lvl]++;
        }
    r.last = lvl; r.ratio = c.ratio;
    return r;
}

int main(void) {
    for (int m = 0; m < 2; m++) {
        const DrsParams *p = drs_params(m);
        printf("mode %s: budget %u us, drop over it x%d with %d late (hold %u), spike over %u us x%d, raise: a mean under %.0f%% over %u\n",
               m ? "60" : "30", p->budget_us, p->drop_n, p->late_n, p->hold_drop, p->spike_us, p->spike_n, p->up_frac * 100, p->calm_n);
    }
    /* 1. light scenes stay native in both modes */
    { Phase ph[] = { { 4000, 8000, 1500, 3000 } }; Run a = run(1, 1, ph, 1, 0), b = run(0, 1, ph, 1, 0);
      CHECK(a.changes == 0 && b.changes == 0, "light scene changed level (60: %d, 30: %d)", a.changes, b.changes); }
    /* 2. 30 fps, a heavy fight (GPU 40 ms native, 6 ms of it fixed): drops to 720 x 408 (6 + 34 x 0.5625 = 25 ms), stays,
     *    then comes back after it */
    { Phase ph[] = { { 5000, 9000, 1000, 300 }, { 6000, 34000, 1500, 900 }, { 5000, 9000, 1000, 900 } };
      Run a = run(0, 1, ph, 3, 1);
      printf("30 fps fight: %d changes (%d drops, %d raises), frames at 960/720: %d/%d, end level %d\n",
             a.changes, a.drops, a.raises, a.frames_at[0], a.frames_at[1], a.last);
      CHECK(a.maxl >= 1 && a.first_drop_at >= 300 && a.first_drop_at < 300 + 12, "30 fps: drop late or missing (at %d)", a.first_drop_at);
      CHECK(a.last == 0, "30 fps: not back to native after the fight (level %d)", a.last);
      CHECK(a.changes <= 5, "30 fps: %d changes (oscillation?)", a.changes); }
    /* 3. 60 fps, a medium scene (GPU 19 ms native, 4 ms fixed): 720 x 408 (12.4 ms); must not flip back and forth */
    { Phase ph[] = { { 3000, 6000, 800, 200 }, { 4000, 15000, 1200, 3000 }, { 3000, 6000, 800, 600 } };
      Run a = run(1, 1, ph, 3, 1);
      printf("60 fps medium: %d changes (%d drops, %d raises), frames at 960/720: %d/%d, end level %d\n",
             a.changes, a.drops, a.raises, a.frames_at[0], a.frames_at[1], a.last);
      CHECK(a.first_drop_at >= 200 && a.first_drop_at <= 200 + 6, "60 fps: drop late (at %d)", a.first_drop_at);
      CHECK(a.changes <= 8, "60 fps: %d changes in 3800 frames (oscillation?)", a.changes);
      CHECK(a.last == 0, "60 fps: not back to native (level %d)", a.last); }
    /* 4. 60 fps, a scene right at the edge of 960 x 544 (native 16.0 ms +- 1.5): the prediction from 720 x 408 must keep
     *    it from raising into a level it then has to leave again and again */
    { Phase ph[] = { { 4000, 12000, 1500, 6000 } };
      Run a = run(1, 1, ph, 1, 0);
      printf("60 fps edge: %d changes (%d drops, %d raises), frames at 960/720: %d/%d\n",
             a.changes, a.drops, a.raises, a.frames_at[0], a.frames_at[1]);
      CHECK(a.changes <= 6, "60 fps edge: %d changes in 100 s", a.changes); }
    /* 5. a single spike (one 80 ms frame) at 30 fps: one level at most, and back later */
    { Phase ph[] = { { 5000, 9000, 500, 300 }, { 70000, 10000, 0, 1 }, { 5000, 9000, 500, 600 } };
      Run a = run(0, 1, ph, 3, 1);
      CHECK(a.maxl <= 1, "30 fps single spike dropped to level %d", a.maxl);
      CHECK(a.last == 0, "30 fps single spike: not back (level %d)", a.last); }
    /* 6. disabled: always 0 */
    { Phase ph[] = { { 6000, 60000, 1000, 500 } }; Run a = run(1, 0, ph, 1, 0);
      CHECK(a.maxl == 0, "disabled but reached level %d", a.maxl); }
    /* 7. very heavy (native 60 ms at 30 fps): straight to the lowest level within a few frames */
    { Phase ph[] = { { 5000, 9000, 500, 100 }, { 8000, 52000, 2000, 400 } };
      Run a = run(0, 1, ph, 2, 1);
      CHECK(a.last == DRS_LEVELS - 1 && a.first_drop_at < 100 + 8, "30 fps very heavy: level %d, first drop at %d", a.last, a.first_drop_at); }
    /* 8. CPU-bound at 30 fps (main thread 45 ms, GPU 36 ms native): late frames, but the GPU is not the limit: no drop */
    { Phase ph[] = { { 6000, 30000, 1500, 3000, 45000 } };
      Run a = run(0, 1, ph, 1, 1);
      CHECK(a.maxl == 0, "30 fps CPU-bound dropped (level %d)", a.maxl); }
    /* 9. 1_31's start at 30 fps (run 2): native GPU 30.5 ms +- 2, never a late frame: stays native (the first rules
     *    dropped here) */
    { Phase ph[] = { { 12000, 18500, 2000, 3000 } };
      Run a = run(0, 1, ph, 1, 1);
      CHECK(a.maxl == 0 && a.late == 0, "30 fps on-time native dropped (level %d, late %d)", a.maxl, a.late); }
    /* 10. 1_31 at 60: native 34 ms (12 fixed + 22 fill): down at once, and stays (720 x 408 is 24.4 ms: never fits) */
    { Phase ph[] = { { 12000, 22000, 1500, 3000, 15000 } };
      Run a = run(1, 1, ph, 1, 1);
      CHECK(a.changes == 1 && a.last == 1 && a.first_drop_at < 8, "60 fps 1_31: %d changes, level %d, drop at %d", a.changes, a.last, a.first_drop_at); }
    /* 11. the ratio learned on a 12 + 22 ms scene (real ratio (12 + 22) / (12 + 12.4) = 1.39) after a drop and a raise */
    { Phase ph[] = { { 12000, 22000, 500, 400 }, { 3000, 6000, 300, 600 } };
      Run a = run(0, 1, ph, 2, 1);
      printf("ratio learned: %.2f\n", a.ratio);
      CHECK(a.ratio > 1.25f && a.ratio < 1.6f, "ratio %.2f", a.ratio);
      CHECK(a.last == 0, "not back to native after the heavy part (level %d)", a.last); }
    /* 12. a quiet 30 fps scene at 720 x 408 that fits at native with the real ratio (native 29 ms: 12 + 17): after a
     *     heavy start it comes back (the first rules' all-fill prediction, 21.6 x 1.78 = 38 ms, never let it) */
    { Phase ph[] = { { 14000, 30000, 1000, 300 }, { 12000, 17000, 1000, 1200 } };
      Run a = run(0, 1, ph, 2, 1);
      CHECK(a.last == 0 && a.first_raise_at > 0, "30 fps quiet at 29 ms native: level %d (raise at %d)", a.last, a.first_raise_at); }
    /* 13. run 3's 30 fps fight: CPU 30-40 ms (late frames all along), GPU native ~32-36, 720 ~24: after one drop it must
     *     not flip back and forth while the frames stay late (the first version raised and dropped 4 times in 20 s) */
    { Phase ph[] = { { 10000, 25000, 2500, 1500, 36000 } };
      Run a = run(0, 1, ph, 1, 1);
      CHECK(a.changes <= 1, "30 fps CPU + GPU fight: %d changes", a.changes); }
    /* 14. a one-off 90 ms GPU frame then a normal scene: the ratio is not learned from it */
    { Phase ph[] = { { 5000, 20000, 500, 300 }, { 90000, 0, 0, 3 }, { 5000, 20000, 500, 600 } };
      Run a = run(0, 1, ph, 3, 1);
      printf("ratio after a one-off: %.2f\n", a.ratio);
      CHECK(a.ratio > 1.3f && a.ratio < 1.6f, "ratio %.2f after a one-off (true 1.54, from the raise)", a.ratio); }
    printf(fails ? "%d FAILED\n" : "PASS\n", fails);
    return fails != 0;
}
