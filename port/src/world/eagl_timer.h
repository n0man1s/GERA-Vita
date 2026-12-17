/* The engine's message timer (start / restart, stop): v-blanks counted down by its owner's frame
 * step, which sends msg when it runs out. Used by the soldiers' AI (eagl_npcsm.c) and the vehicles' AI
 * (eagl_vehai.c); each owner keeps its own countdown loop. Original GERA code. */
#pragma once

typedef struct {
    int on;
    float left; /* v-blanks */
    int msg;
} EaglTimer;

static inline void eagl_timer_start(EaglTimer *t, float vblanks, int msg) {
    t->on = 1;
    t->left = vblanks;
    t->msg = msg;
}
static inline void eagl_timer_stop(EaglTimer *t) {
    t->on = 0;
}
