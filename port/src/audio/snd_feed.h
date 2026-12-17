/* GERA stream feeder: opens, reads and decodes SCHl streams ahead of the mixer, on its own thread (Vita core 2),
 * into one ring buffer per stream, so the mixer never waits for the memory card or a block decode.
 * One producer (the feeder thread) and one consumer (the mixer) per ring. Not a part of the original engine
 * (SndLib streams through its own buffers): only where the work runs changes, not what plays. */
#ifndef SND_FEED_H
#define SND_FEED_H
#include <stdio.h>
#include "audio/snd_stream.h"

typedef struct SndFeed SndFeed;

int snd_feed_start(void); /* the feeder thread (Vita); without it snd_feed_pump fills the rings */
void snd_feed_stop(void);
void snd_feed_pump(void); /* host builds: one synchronous fill of every ring */

/* A stream in a file region, opened by the feeder (no I/O here). loop: rewind at the end. */
SndFeed *snd_feed_new(FILE *f, long offset, long len, int loop);
/* 0 while opening, -1 if the stream could not be opened, else 1 or 2 */
void snd_feed_set_loop(SndFeed *fd, int loop); /* e.g. the ambient track, set after it starts */
int snd_feed_channels(const SndFeed *fd);
const SndHeader *snd_feed_header(const SndFeed *fd); /* valid once snd_feed_channels() > 0 */
/* Up to n frames (interleaved, the stream's channel count); never blocks; fewer = not decoded yet or the end */
int snd_feed_read(SndFeed *fd, float *out, int n);
int snd_feed_ended(const SndFeed *fd); /* opened, decoded to the end, and read out */
void snd_feed_close(SndFeed *fd);
void snd_feed_timing(uint32_t *read_max, uint32_t *loop_max); /* (measurement, us; reset) */
uint32_t snd_feed_prof_gap(void);                             /* (measurement, us; reset; its own maximum) */
uint32_t snd_feed_underruns(void); /* since the last call (diagnostics) */ /* freed by the feeder */
/* Waits until the feeder has freed every closed feed (before the files they read are closed). */
void snd_feed_drain(void);
#endif
