/* EA sound containers: BNKl banks (.abk), BIG4 archives of SCHl streams (Str.ast), SCHl streams (.hab, .mus).
 * SCHl stream = SCHl (PT/GSTR header) SCCl (block count) SCDl* (blocks) SCEl (end). An SCDl block holds a
 * sample count (big-endian in GSTR streams; bit 31 = the decoder keeps its state) and one data offset per
 * channel, then the data. */
#ifndef SND_STREAM_H
#define SND_STREAM_H
#include <stdio.h>
#include "audio/snd_codec.h"

typedef struct {
    SndHeader h;
    /* the whole bank (data offsets are bank-relative) */
    const uint8_t *bank;
    size_t bank_len;
    const uint8_t *data;
    size_t data_len;
    /* planar stereo Xbox IMA (tag 0x89): channel 1's blocks; NULL otherwise
     * (then data holds channel 0's alone) */
    const uint8_t *data1;
    size_t data1_len;
} SndBankSound;

int snd_bank_count(const uint8_t *bank, size_t n);
/* Sound `index` of a BNKl v5 bank; returns -1 if the slot is empty or invalid. */
int snd_bank_sound(const uint8_t *bank, size_t n, int index, SndBankSound *out);
/* Decodes a whole bank sound to interleaved floats (malloc'd). */
float *snd_decode_ram(const SndBankSound *s, size_t *frames);

/* BIG4: entry by index; name (e.g. "_B95B4148_0.hab") optional out. */
int snd_big4_count(const uint8_t *d, size_t n);
int snd_big4_entry(const uint8_t *d, size_t n, int index, const uint8_t **data, size_t *len, const char **name);

typedef struct SndStream SndStream;
SndStream *snd_stream_open_mem(const uint8_t *d, size_t n);
/* Streams from a file region (offset .. offset+len) block by block. */
SndStream *snd_stream_open_file(FILE *f, long offset, long len);
const SndHeader *snd_stream_header(const SndStream *s);
/* Reads up to n frames (interleaved floats); 0 at the end of the stream. */
int snd_stream_read(SndStream *s, float *out, int n);
/* Back to the first block. */
void snd_stream_rewind(SndStream *s);
void snd_stream_close(SndStream *s);
#endif
