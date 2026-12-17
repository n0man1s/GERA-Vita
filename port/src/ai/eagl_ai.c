/* The NPC AI controller's movement parts (see eagl_ai.h). Original GERA code. */
#include "ai/eagl_ai.h"
#include <string.h>

void eagl_ai_init(EaglAI *ai, const EaglNav *nav, EaglAction *act) {
    memset(ai, 0, sizeof(*ai));
    ai->nav = nav;
    ai->act = act;
    ai->pf.last_area = -1;
    ai->mc.lead = 0.0f;
}
void eagl_ai_set_destination(EaglAI *ai, const float p[3], int target_mode, int param) {
    memcpy(ai->mc.final_dest, p, 12);
    ai->mc.target_mode = target_mode;
    ai->mc.target_param = param;
}
static void path_add(EaglMoveComp *mc, const float p[3]) {
    if (mc->path.n < 64) memcpy(mc->path.p[mc->path.n++], p, 12);
}
/* the network finder's reset */
void eagl_ai_finder_reset(EaglAI *ai) {
    ai->mc.mode = 0;
    eagl_path_reset(&ai->pf);
    ai->mc.teleport_on = 0;
}
void eagl_ai_set_direct(EaglAI *ai, const float p[3]) {
    /* the planners in +0x864 / +0x868 reset (the spline path's, not ported, and the network finder's) */
    eagl_ai_finder_reset(ai);
    ai->mc.mode = 3;
    memcpy(ai->mc.final_dest, p, 12);
    ai->mc.path.cur = 0;
    ai->mc.path.n = 0;
    path_add(&ai->mc, p);
}
static void refresh(EaglAI *ai) {
    if (ai->mc.target_mode == 1 || ai->mc.target_mode == 2) {
        float t[3];
        if (ai->target_pos && ai->target_pos(ai->u, ai->mc.target_mode == 2, ai->mc.lead, t))
            memcpy(ai->mc.final_dest, t, 12);
    }
}
static int search(EaglAI *ai, const float pos[3], const float dest[3], int partial_ok) {
    float path[64][3];
    int np = 0;
    int r = eagl_path_find(&ai->pf, ai->nav, pos, dest, partial_ok, path, &np, 64);
    if (r == 1) {
        ai->mc.path.n = 0;
        ai->mc.path.cur = 0;
        for (int i = 0; i < np; i++) path_add(&ai->mc, path[i]);
    }
    return r;
}
int eagl_ai_find_path(EaglAI *ai, const float pos[3], const float p[3]) {
    eagl_ai_finder_reset(ai);
    eagl_ai_set_destination(ai, p, 0, 0);
    return search(ai, pos, p, 0) != 0;
}
int eagl_ai_replan(EaglAI *ai, const float pos[3], int partial_ok) {
    eagl_ai_finder_reset(ai);
    refresh(ai);
    float d[3];
    memcpy(d, ai->mc.final_dest, 12);
    int r = search(ai, pos, d, partial_ok);
    if (r < 0) {
        ai->mc.mode = 0;
        return r;
    }
    ai->mc.mode = 2;
    return 1;
}
void eagl_ai_teleport(EaglAI *ai, const float p[3]) {
    ai->mc.teleport_on = 1;
    memcpy(ai->mc.teleport, p, 12);
}

void eagl_ai_update(EaglAI *ai, const float pos[3], float clock) {
    eagl_path_track(&ai->pf, ai->nav, pos);
    if (ai->mc.mode == 3) {
        if (ai->mc.refresh_at <= clock)
            ai->mc.refresh_at = clock + 0.1f;
        else
            refresh(ai);
    }
}

int eagl_ai_run_to_point(EaglAI *ai, const float pos[3], const float p[3], int direct) {
    if (direct) {
        eagl_ai_set_direct(ai, p);
        eagl_action_post(ai->act, 2, 0xef, 2, 0);
        return 1;
    }
    eagl_ai_set_destination(ai, p, 0, 0);
    if (eagl_ai_replan(ai, pos, 1) == 1) {
        eagl_action_post(ai->act, 2, 0xef, 2, 0);
        return 1;
    }
    return 0;
}
