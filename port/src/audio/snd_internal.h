/* GERA audio runtime: the parts of the alias layer (snd.c) that the game-side speech manager (snd_speech.c) uses.
 * Not for the game code: see snd.h. */
#ifndef SND_INTERNAL_H
#define SND_INTERNAL_H
#include <stdint.h>

typedef struct {
    int rec;
    float vol;
    int pitch;
} SndPick; /* one chosen record and the original draws */

/* the alias's records chosen (the chance roll, the variation groups' weighted picks and each record's volume
 * and pitch draw from the game's generator); returns how many (0: nothing would play) */
int snd_i_choose(uint32_t alias, SndPick *out, int max);
/* the picks started at pos, following owner (NULL none); sub: the alias whose subtitle shows when the first
 * instance starts (0 none). Returns the instance's handle, 0 if nothing started */
uint32_t snd_i_start(const SndPick *p, int n, const float *pos, const void *owner, uint32_t sub);
/* the record's key for the repeat check (+0x7c the sample index, +0x80 the bank mask through) */
void snd_i_pick_key(const SndPick *p, int *idx, uint32_t *mask);
int snd_i_pick_chan(const SndPick *p); /* +0x50: the stream channel (ff3a7b97), -1 none */
uint32_t snd_i_rand(void);             /* the game's generator */
int snd_i_paused(void);                /* every sound held (the manager's +0x50) */
/* on every instance of the handle: the lip sync filter */
void snd_i_lip_on(uint32_t h);

/* snd_speech.c */
void snd_speech_reset(void);
void snd_speech_step(float vb);
#endif
