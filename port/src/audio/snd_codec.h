/* EA SndLib 9.02 sound headers and decoders, as used by the Xbox build of GoldenEye: Rogue Agent.
 * Reimplemented from the executable:
 *   - PT / GSTR header tags (defaults: 24000 Hz, 1 channel, codec 8)
 *   - codec 0x14 Xbox IMA ADPCM        (played natively by DirectSound on the Xbox)
 *   - codec 0x0a EA-XA (float state, 15-byte frames of 28 samples, 0xEE = raw PCM frame)
 *   - codec 0x04 MicroTalk 10:1 (UTK) header, frame, synthesis, 0xEE PCM inserts
 *   - codec 0x17 EALayer3 v1 frame loop / header byte / side info
 * Decoders produce float samples in the 16-bit range, as the engine's do. */
#ifndef SND_CODEC_H
#define SND_CODEC_H
#include <stdint.h>
#include <stddef.h>

enum {
    SND_CODEC_S16 = 8,
    SND_CODEC_EAXA = 0x0a,
    SND_CODEC_MT10 = 0x04,
    SND_CODEC_MT5 = 0x16,
    SND_CODEC_XBOXADPCM = 0x14,
    SND_CODEC_EAL3 = 0x17
};

typedef struct {
    int gstr;           /* header was "GSTR" (music streams: big-endian block fields) */
    int version;        /* tag 0x80 */
    int priority;       /* tag 0x06 */
    int channels;       /* tag 0x82, default 1 */
    int rate;           /* tag 0x84, default 24000 */
    int codec;          /* tag 0xa0, default 8 */
    uint32_t samples;   /* tag 0x85 */
    int32_t loop_start; /* tag 0x86, -1 = none */
    int32_t loop_end;   /* tag 0x87 */
    uint32_t data_off;  /* tag 0x88: channel 0's data (+4) */
    uint32_t data_off1; /* tag 0x89: channel 1's data (+8; 0x94 / 0x95 / 0xa2 / 0xa3 would be channels 2..5) */
    /* tag 0x89 present: the channels are stored one after the other (planar), each in its own
     * mono blocks; every multi-channel bank sound of the game is so (24, all Xbox IMA stereo) */
    int has_off1;
    uint32_t flags; /* tag 0x8c */
    size_t size;    /* header bytes after the 4/8-byte magic */
} SndHeader;

/* Parses a PT/GSTR header at p ("PT.." or "GSTR...."). Returns 0 on success. */
int snd_header_parse(const uint8_t *p, size_t n, SndHeader *h);

/* ---- Xbox IMA ADPCM: 36-byte blocks per channel, 64 samples (header sample + 63 nibbles) ---- */
/* Decodes `frames` frames of interleaved Xbox ADPCM (blocks interleaved per channel) into floats (interleaved). */
size_t snd_xima_decode(const uint8_t *src, size_t srclen, int channels, float *out, size_t maxframes);
/* (GERA) one mono block (36 bytes) straight to 16 bits, dst[0], dst[stride] ..:
 * the same 64 samples as snd_xima_decode through snd_f2s. snd_xima_init builds its table (call it once, before). */
void snd_xima_init(void);
void snd_xima_block_s16(const uint8_t *src, int16_t *dst, int stride);

/* ---- EA-XA (mono, one decoder per channel) ---- */
typedef struct {
    float h1, h2;
} SndXA;
/* Decodes up to n samples (a multiple of 28 except at the end) from *p; returns samples written. */
int snd_xa_decode(SndXA *s, const uint8_t **p, const uint8_t *end, float *out, int n);

/* ---- MicroTalk (UTK) ---- */
typedef struct {
    const uint8_t *ptr, *end;
    uint32_t bits_value;
    int bits_count;
    int reduced_bw, multipulse_thresh;
    /* one block in the engine's order (object +0x14): fixed gains, rc, synthesis history, adaptive codebook,
     * frame. Pitch lags reach up to 39 floats before the codebook, i.e. into the history / rc / gains. */
    float mem[64 + 12 + 12 + 324 + 432];
    int frame_left; /* decoded samples not yet returned */
    int pcm_next;   /* the marker before the current frame was 0xEE: a PCM insert follows it */
} SndMT;
/* Starts a sound / block: data begins with the marker byte. parse_header: the UTK header follows. */
void snd_mt_start(SndMT *s, const uint8_t *data, const uint8_t *end, int parse_header);
/* Next stream block: new data, decoder state and any partly returned frame are kept;
 * first = this is the stream's first block (header parsed, state cleared). */
void snd_mt_continue(SndMT *s, const uint8_t *data, const uint8_t *end, int first);
/* Decodes up to n samples; returns samples written (0 at end of data). */
int snd_mt_decode(SndMT *s, float *out, int n);

/* ---- EALayer3 v1 (via standard MPEG frames, decoded by minimp3) ---- */
typedef struct SndL3 SndL3;
SndL3 *snd_l3_new(int channels);
void snd_l3_free(SndL3 *d);
/* Restarts the decoder (stream start: the first 1105 samples are skipped, as the engine does). */
void snd_l3_reset(SndL3 *d);
/* Feeds one block's data (marker byte + frames ...) holding `samples` samples. Decoded samples are queued. */
int snd_l3_feed(SndL3 *d, const uint8_t *data, size_t len, uint32_t samples);
/* Takes up to n frames of decoded samples (interleaved floats). */
int snd_l3_read(SndL3 *d, float *out, int n);
int snd_l3_available(const SndL3 *d);

static inline int16_t snd_f2s(float x) {
    if (x >= 32767.0f) return 32767;
    if (x <= -32768.0f) return -32768;
    return (int16_t)(x < 0 ? x - 0.5f : x + 0.5f);
}
#endif
