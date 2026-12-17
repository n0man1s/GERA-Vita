/* the music's combat intensity (see eagl_music.h) */
#include "audio/eagl_music.h"

int eagl_music_combat_level(int have_player, uint32_t flags, float hp_total, float hp, const float pos[3],
                            const EaglAgent *head) {
    if (!have_player) return -1;                   /* = 0 */
    if (flags & (1u << 20 | 1u << 18)) return 100; /* player (the player) */
    /* (x87) > 0, then < that x 0.35f (the product of two floats, exact at 53 bits) */
    if (hp_total > 0.0f && (double)hp_total * (double)0.35f > (double)hp) return 60;
    int n35 = 0, n20 = 0;
    for (const EaglAgent *a = head; a; a = a->next) {
        if (a->team != 2) continue;
        if (a->kind == 0 && !(a->hp > 0.0f)) continue; /* (+0xd60 <= 0: not alive) */
        if (a->mode < 3 || a->mode > 9) continue;
        /* (this = the agent's position): ((dx dx + dy dy) + dz dz) on the x87 at 53 bits */
        double dx = (double)a->pos[0] - (double)pos[0], dy = (double)a->pos[1] - (double)pos[1],
               dz = (double)a->pos[2] - (double)pos[2];
        double d = dx * dx + dy * dy + dz * dz;
        if (1225.0 < d) continue; /* the square unrounded */
        n35++;
        if (400.0f < (float)d) continue; /* the square rounded to float */
        if (++n20 >= 3) return 60;
    }
    return n35 < 1 ? 20 : 40;
}
