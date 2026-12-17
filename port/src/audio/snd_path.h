/* EA PathFinder 5 interactive music (mus_ctrl.mpf + mus_str.mus), reimplemented after the executable
 * (PATHAUTHOR V5.00.001; code..0x2223xx, game side).
 * Only what the game data uses: one bank, its tracks, section / repeat / segment nodes with intensity-
 * ranged branches and node remaps, events made of BRANCHTO actions, volume fades. */
#ifndef SND_PATH_H
#define SND_PATH_H
#include <stdint.h>
#include <stdio.h>

typedef struct SndPath SndPath;

/* Loads the map (taken over: freed with the player) and the segment file path. */
SndPath *snd_path_open(uint8_t *mpf, size_t mpf_len, const char *mus_path);
void snd_path_close(SndPath *p);

/* API of; track mask -1 = all. */
int snd_path_event(SndPath *p, uint32_t code); /* bits 0..23 event id, 24..27 bank mask */
void snd_path_flush(SndPath *p);               /* cancel every queued event */
void snd_path_intensity(SndPath *p, int v);    /* 0..127 */
void snd_path_latency(SndPath *p, int ms);
void snd_path_master(SndPath *p, int v);                  /* 0..100 */
void snd_path_fade(SndPath *p, int v, int ms, int curve); /* target 0..127 */
void snd_path_base(SndPath *p, int v); /* (GERA) the tracks' volume (+3) and a running fade's target set to v, 0..127 */
void snd_path_pause(SndPath *p, int on);                  /* every track: no tick runs while on */
void snd_path_stop(SndPath *p);
/* the de-click residual of the segments stopped or ended since the last call, added into res[2] and cleared */
void snd_path_take_res(SndPath *p, float res[2]);

/* The scheduler at PathFinder time now_ms (the 100 Hz timer's ticks / 100 x 1000, truncated).
 * fast = mode 'B' (SndLib's service thread, every 10 ms: the fades); main = mode ' ' (the game's timer task, every
 * 5 ticks from the main loop: the events, the fades and the segment advances). */
void snd_path_tick_fast(SndPath *p, uint32_t now_ms);
void snd_path_tick_main(SndPath *p, uint32_t now_ms);
/* Mixes n stereo frames at the music's rate into out (adds). Returns frames produced (0 when silent). */
int snd_path_render(SndPath *p, float *out, int n);
int snd_path_rate(const SndPath *p);

/* The SndLib voices (channels) the playing tracks' segment streams hold: 0 when none plays. */
int snd_path_channels(const SndPath *p);
/* Debug: current node of track 0 and the number of queued segments. */
int snd_path_node(const SndPath *p, int *queued);
/* Host test hook: called with (track, node) whenever a segment node is queued. */
extern void (*snd_path_trace)(int track, int node, uint32_t now_ms);
#endif
