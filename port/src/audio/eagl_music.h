/* The music's combat intensity, applied (snd_music_combat) every gameplay step after
 * the world step (the state handler, after SndLib's frame). */
#ifndef EAGL_MUSIC_H
#define EAGL_MUSIC_H
#include <stdint.h>
#include "ai/eagl_percept.h"

/* for player 0 (have_player 0 -> -1):
 *   100  the player in the meat-shield states (+0x240 bits 20 / 18);
 *    60  the player's health below 0.35 x PlayerHealthTotal (only when the total is above 0);
 *    60  three agents of team 2 within 20 m;
 *    40  any agent of team 2 within 35 m;
 *    20  otherwise.
 * The agents are the AI list's whose team (+0xb4c) is 2, alive (an NPC AI's
 * health +0xd60 above 0 and not seated in a vehicle; the AIPlayer always) and in AI mode (+0x28) 3..9; the distance is
 * x87 square (53-bit) from the AI's copy of its position to
 * the player node's position (+0xa0..), against 35 x 35 unrounded and 20 x 20 rounded to a float. */
int eagl_music_combat_level(int have_player, uint32_t flags, float hp_total, float hp, const float pos[3],
                            const EaglAgent *head);
#endif
