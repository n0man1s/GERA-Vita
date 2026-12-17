/* GERA, 60 FPS Mode: helpers for the original's code that assumes one update per
 * 30 Hz frame (2 v-blanks). The original runs every update once per presented frame at any frame length of 2 v-blanks
 * or more (a late 3-v-blank frame is still one update), so a frame of 2 or more v-blanks keeps the original's code path
 * exactly; only frames shorter than 2 v-blanks (60 FPS Mode) are scaled or held back to the same rate per second.
 * vb: the step in v-blanks the caller's update runs with. */
#pragma once
#include <math.h>

/* a frame shorter than the original's 30 Hz update (0 and below: the original's own special cases, left alone) */
static inline int step_is_short(float vb) {
    return 0.0f < vb && vb < 2.0f;
}

/* the fraction of a 30 Hz update this step is: vb / 2 for a short step, else 1 (the original's whole update) */
static inline float step_fraction(float vb) {
    return step_is_short(vb) ? vb * 0.5f : 1.0f;
}

/* k^(vb / 2): an update's factor (a decay, a lerp's keep) for a short step; k itself otherwise (the caller keeps its
 * own expression for the original path). k below 0 is not a decay: taken as 0 for a short step. */
static inline float step_pow(float k, float vb) {
    return step_is_short(vb) ? (k > 0.0f ? powf(k, vb * 0.5f) : 0.0f) : k;
}

/* The 30 Hz gate, for code that must run once per original update (per-update counters, gates, random rolls): call
 * it once per frame with the frame's step; it returns the v-blanks to run the update with, or -1 to skip this frame.
 * With no short step pending it returns vb at once (the original, at every frame of 2 v-blanks or more). Short steps
 * are summed until they reach 2 v-blanks; the update then runs once with the sum. *acc starts at 0 (reset it with
 * the owner's state). */
static inline float step_gate(float *acc, float vb) {
    if (*acc == 0.0f && !step_is_short(vb)) return vb;
    *acc += vb;
    if (*acc < 2.0f) return -1.0f;
    float r = *acc;
    *acc = 0.0f;
    return r;
}
