/* EA SndLib decoders (see snd_codec.h). Own implementation of the behaviour traced in the executable;
 * the MPEG Layer III core is minimp3 (CC0), fed standard frames rebuilt from EALayer3 granules. */
#include "audio/snd_codec.h"
#include <string.h>
#include <stdlib.h>

/* ------------------------------------------------------------------ headers */
int snd_header_parse(const uint8_t *p, size_t n, SndHeader *h) {
    memset(h, 0, sizeof *h);
    h->channels = 1;
    h->rate = 24000;
    h->codec = SND_CODEC_S16;
    h->loop_start = -1;
    h->loop_end = -1;
    size_t o;
    if (n >= 8 && !memcmp(p, "GSTR", 4)) {
        h->gstr = 1;
        o = 8;
    } else if (n >= 4 && p[0] == 'P' && p[1] == 'T')
        o = 4;
    else
        return -1;
    while (o < n) {
        int k = p[o++];
        if (k == 0xff) break;
        if (k == 0xfc || k == 0xfd || k == 0xfe) continue; /* sub-header markers */
        if (o >= n) return -1;
        int len = p[o++];
        uint32_t v = 0;
        for (int i = 0; i < len && o < n; i++) v = v << 8 | p[o++];
        switch (k) {
            case 0x06: h->priority = (int)v; break;
            case 0x80: h->version = (int)v; break;
            case 0x82: h->channels = (int)v; break;
            case 0x84: h->rate = (int)v; break;
            case 0x85: h->samples = v; break;
            case 0x86: h->loop_start = (int32_t)v; break;
            case 0x87: h->loop_end = (int32_t)v; break;
            case 0x88: h->data_off = v; break;
            case 0x89:
                h->data_off1 = v;
                h->has_off1 = 1;
                break;
            case 0x8c: h->flags = v; break;
            case 0xa0: h->codec = (int)v; break;
            default: break;
        }
    }
    h->size = o;
    return 0;
}

/* ------------------------------------------------------------------ Xbox IMA ADPCM */
static const int16_t ima_step[89] = {
    7,    8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,   28,
    31,   34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,  118,
    130,  143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,   408,   449,  494,
    544,  598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878, 2066,
    2272, 2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845, 8630,
    9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};
static const int8_t ima_index[16] = { -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8 };

static inline int ima_nibble(int *pred, int *idx, int nib) {
    int step = ima_step[*idx];
    int diff = step >> 3;
    if (nib & 1) diff += step >> 2;
    if (nib & 2) diff += step >> 1;
    if (nib & 4) diff += step;
    if (nib & 8) diff = -diff;
    int p = *pred + diff;
    if (p > 32767)
        p = 32767;
    else if (p < -32768)
        p = -32768;
    *pred = p;
    *idx += ima_index[nib];
    if (*idx < 0)
        *idx = 0;
    else if (*idx > 88)
        *idx = 88;
    return p;
}

size_t snd_xima_decode(const uint8_t *src, size_t srclen, int channels, float *out, size_t maxframes) {
    size_t blk = 36u * (size_t)channels, frames = 0;
    for (size_t o = 0; o + blk <= srclen && frames + 64 <= maxframes; o += blk) {
        for (int c = 0; c < channels; c++) {
            const uint8_t *h = src + o + 4 * c;
            int pred = (int16_t)(h[0] | h[1] << 8), idx = h[2];
            if (idx > 88) idx = 88;
            const uint8_t *d = src + o + 4 * channels;
            /* 64 samples per block: the header sample, then 63 nibbles (the last nibble is not used) */
            out[frames * channels + c] = (float)pred;
            for (int i = 0; i < 63; i++) {
                /* 4-byte words per channel, interleaved: 8 samples per word, low nibble first */
                int w = i >> 3, b = (i & 7) >> 1;
                int byte = d[(w * channels + c) * 4 + b];
                int nib = (i & 1) ? byte >> 4 : byte & 15;
                out[(frames + 1 + i) * channels + c] = (float)ima_nibble(&pred, &idx, nib);
            }
        }
        frames += 64;
    }
    return frames;
}

/* ima_nibble's result for every index and nibble: the (signed) difference x 256 + the next index */
static int32_t ima_tab[89][16];
void snd_xima_init(void) {
    for (int i = 0; i < 89; i++)
        for (int n = 0; n < 16; n++) {
            int idx = i, step = ima_step[i], diff = step >> 3;
            if (n & 1) diff += step >> 2;
            if (n & 2) diff += step >> 1;
            if (n & 4) diff += step;
            if (n & 8) diff = -diff;
            idx += ima_index[n];
            if (idx < 0)
                idx = 0;
            else if (idx > 88)
                idx = 88;
            ima_tab[i][n] = diff * 256 + idx;
        }
}
static inline int ima_clamp(int p) {
#ifdef __ARM_FEATURE_SAT
    return __builtin_arm_ssat(p, 16);
#else
    return p > 32767 ? 32767 : p < -32768 ? -32768 : p;
#endif
}
void snd_xima_block_s16(const uint8_t *src, int16_t *dst, int stride) {
    int pred = (int16_t)(src[0] | src[1] << 8), idx = src[2];
    if (idx > 88) idx = 88;
    *dst = (int16_t)pred;
    dst += stride;
    const uint8_t *d = src + 4;
    for (int i = 0; i < 32; i++) { /* (mono: the bytes in order, low nibble first) */
        int byte = d[i];
        int32_t e = ima_tab[idx][byte & 15];
        pred = ima_clamp(pred + (e >> 8));
        idx = e & 255;
        *dst = (int16_t)pred;
        dst += stride;
        if (i == 31) break; /* (the last nibble is not used) */
        e = ima_tab[idx][byte >> 4];
        pred = ima_clamp(pred + (e >> 8));
        idx = e & 255;
        *dst = (int16_t)pred;
        dst += stride;
    }
}

/* ------------------------------------------------------------------ EA-XA */
static const float xa_c1[4] = { 0.0f, 0.9375f, 1.796875f, 1.53125f };
static const float xa_c2[4] = { 0.0f, 0.0f, -0.8125f, -0.859375f };

int snd_xa_decode(SndXA *s, const uint8_t **pp, const uint8_t *end, float *out, int n) {
    const uint8_t *p = *pp;
    int done = 0;
    while (done + 28 <= n) {
        if (p >= end) break;
        if (p[0] == 0xEE) { /* raw frame: history (BE), 28 BE samples */
            if (p + 61 > end) break;
            s->h1 = (float)(int16_t)(p[1] << 8 | p[2]);
            s->h2 = (float)(int16_t)(p[3] << 8 | p[4]);
            for (int i = 0; i < 28; i++) out[done + i] = (float)(int16_t)(p[5 + 2 * i] << 8 | p[6 + 2 * i]);
            p += 61;
        } else {
            if (p + 15 > end) break;
            int ci = p[0] >> 4, sh = p[0] & 15;
            float c1 = xa_c1[ci & 3], c2 = xa_c2[ci & 3];
            float h1 = s->h1, h2 = s->h2;
            for (int i = 0; i < 14; i++) {
                int b = p[1 + i];
                int n0 = b >> 4, n1 = b & 15;
                /* table: signed nibble << (12 - shift), zero for shift > 12 */
                float t0 = sh <= 12 ? (float)((int)((int8_t)(n0 << 4) >> 4) * (1 << (12 - sh))) : 0.0f;
                float t1 = sh <= 12 ? (float)((int)((int8_t)(n1 << 4) >> 4) * (1 << (12 - sh))) : 0.0f;
                float a = h1 * c1 + t0 + h2 * c2;
                out[done + 2 * i] = a;
                float b2 = a * c1 + t1 + h1 * c2;
                out[done + 2 * i + 1] = b2;
                h2 = a;
                h1 = b2;
            }
            s->h1 = h1;
            s->h2 = h2;
            p += 15;
        }
        done += 28;
    }
    *pp = p;
    return done;
}

/* ------------------------------------------------------------------ MicroTalk (UTK) */
static const float utk_rc_table6[64] = { 0.0f,
                                         -0.99677598476409912f,
                                         -0.99032700061798096f,
                                         -0.98387902975082397f,
                                         -0.97742998600006104f,
                                         -0.97098201513290405f,
                                         -0.96453398466110229f,
                                         -0.95808500051498413f,
                                         -0.95163702964782715f,
                                         -0.93075358867645264f,
                                         -0.90495967864990234f,
                                         -0.87916672229766846f,
                                         -0.85337370634078979f,
                                         -0.82757949829101562f,
                                         -0.80178660154342651f,
                                         -0.77599161863327026f,
                                         -0.75019848346710205f,
                                         -0.72440552711486816f,
                                         -0.69861072301864624f,
                                         -0.67063522338867188f,
                                         -0.61904764175415039f,
                                         -0.56746029853820801f,
                                         -0.51587283611297607f,
                                         -0.46428570151329041f,
                                         -0.41269841790199280f,
                                         -0.36111110448837280f,
                                         -0.30952379107475281f,
                                         -0.25793650746345520f,
                                         -0.20634919404983521f,
                                         -0.15476189553737640f,
                                         -0.10317460447549820f,
                                         -0.05158730223774910f,
                                         0.0f,
                                         0.05158730223774910f,
                                         0.10317460447549820f,
                                         0.15476189553737640f,
                                         0.20634919404983521f,
                                         0.25793650746345520f,
                                         0.30952379107475281f,
                                         0.36111110448837280f,
                                         0.41269841790199280f,
                                         0.46428570151329041f,
                                         0.51587283611297607f,
                                         0.56746029853820801f,
                                         0.61904764175415039f,
                                         0.67063522338867188f,
                                         0.69861072301864624f,
                                         0.72440552711486816f,
                                         0.75019848346710205f,
                                         0.77599161863327026f,
                                         0.80178660154342651f,
                                         0.82757949829101562f,
                                         0.85337370634078979f,
                                         0.87916672229766846f,
                                         0.90495967864990234f,
                                         0.93075358867645264f,
                                         0.95163702964782715f,
                                         0.95808500051498413f,
                                         0.96453398466110229f,
                                         0.97098201513290405f,
                                         0.97742998600006104f,
                                         0.98387902975082397f,
                                         0.99032700061798096f,
                                         0.99677598476409912f };
/* entries 17..48 of the 6-bit table */
#define utk_rc_table5 (utk_rc_table6 + 16)

/* Huffman model (state, low 8 bits -> code) */
static uint8_t utk_codes[2][256];
static const struct {
    int next;
    int bits;
    float value;
} utk_cmds[29] = { { 1, 8, 0.0f }, { 1, 7, 0.0f },  { 0, 8, 0.0f }, { 0, 7, 0.0f },  { 0, 2, 0.0f }, { 0, 2, -1.0f },
                   { 0, 2, 1.0f }, { 0, 3, -1.0f }, { 0, 3, 1.0f }, { 1, 4, -2.0f }, { 1, 4, 2.0f }, { 1, 3, -2.0f },
                   { 1, 3, 2.0f }, { 1, 5, -3.0f }, { 1, 5, 3.0f }, { 1, 4, -3.0f }, { 1, 4, 3.0f }, { 1, 6, -4.0f },
                   { 1, 6, 4.0f }, { 1, 5, -4.0f }, { 1, 5, 4.0f }, { 1, 7, -5.0f }, { 1, 7, 5.0f }, { 1, 6, -5.0f },
                   { 1, 6, 5.0f }, { 1, 8, -6.0f }, { 1, 8, 6.0f }, { 1, 7, -6.0f }, { 1, 7, 6.0f } };
#include "audio/snd_utk_codes.inc" /* utk_codes_init(): the executable's code tables */

#define MT_GAINS(s) ((s)->mem)
#define MT_RC(s)    ((s)->mem + 64)
#define MT_HIST(s)  ((s)->mem + 76)
#define MT_ACB(s)   ((s)->mem + 88)
#define MT_FRAME(s) ((s)->mem + 412)

static inline void mt_refill(SndMT *s) {
    if (s->bits_count < 8) {
        uint32_t b = s->ptr < s->end ? *s->ptr : 0;
        s->ptr++;
        s->bits_value |= b << s->bits_count;
        s->bits_count += 8;
    }
}
static inline int mt_bits(SndMT *s, int n) {
    int v = (int)(s->bits_value & ((1u << n) - 1));
    s->bits_value >>= n;
    s->bits_count -= n;
    mt_refill(s);
    return v;
}
static inline void mt_skip(SndMT *s, int n) {
    s->bits_value >>= n;
    s->bits_count -= n;
    mt_refill(s);
}

static void mt_bits_start(SndMT *s) /* bits=8, value=*ptr++ */
{
    s->bits_value = s->ptr < s->end ? *s->ptr : 0;
    s->ptr++;
    s->bits_count = 8;
}

static void mt_parse_header(SndMT *s) {
    s->reduced_bw = mt_bits(s, 1);
    s->multipulse_thresh = 32 - mt_bits(s, 4);
    float *g = MT_GAINS(s);
    g[0] = 8.0f * (float)(1 + mt_bits(s, 4));
    float mul = 1.04f + (float)mt_bits(s, 6) * 0.001f;
    for (int i = 1; i < 64; i++) g[i] = g[i - 1] * mul;
    /* rc, history and codebook cleared */
    memset(MT_RC(s), 0, (12 + 12 + 324) * sizeof(float));
}

void snd_mt_start(SndMT *s, const uint8_t *data, const uint8_t *end, int parse_header) {
    static int init;
    if (!init) {
        utk_codes_init();
        init = 1;
    }
    s->ptr = data;
    s->end = end;
    s->pcm_next = (s->ptr < s->end && *s->ptr == 0xEE); /* first byte: marker */
    s->ptr++;
    mt_bits_start(s);
    if (parse_header) mt_parse_header(s);
    s->frame_left = 0;
}

void snd_mt_continue(SndMT *s, const uint8_t *data, const uint8_t *end, int first) {
    if (first) {
        snd_mt_start(s, data, end, 1);
        return;
    }
    s->ptr = data;
    s->end = end;
    s->pcm_next = (s->ptr < s->end && *s->ptr == 0xEE);
    s->ptr++;
    mt_bits_start(s);
}

static void mt_excitation(SndMT *s, int use_multipulse, float *out, int stride) {
    int i = 0;
    if (!use_multipulse) {
        while (i < 108) {
            int x = s->bits_value & 3;
            if (x == 1) {
                out[i] = -2.0f;
                mt_skip(s, 2);
            } else if (x == 3) {
                out[i] = 2.0f;
                mt_skip(s, 2);
            } else {
                out[i] = 0.0f;
                mt_skip(s, 1);
            }
            i += stride;
        }
        return;
    }
    int state = 0;
    while (i < 108) {
        int code = utk_codes[state][s->bits_value & 0xff];
        state = utk_cmds[code].next;
        mt_skip(s, utk_cmds[code].bits);
        if (code >= 4) {
            out[i] = utk_cmds[code].value;
            i += stride;
        } else if (code < 2) { /* escape: 7 + run of ones, then sign */
            int x = 7;
            while (mt_bits(s, 1) == 1) x++;
            if (mt_bits(s, 1) != 1) x = -x;
            out[i] = (float)x;
            i += stride;
        } else { /* run of zeros */
            int z = mt_bits(s, 6) + 7;
            if (z * stride + i > 108) z = (108 - i) / stride;
            while (z-- > 0) {
                out[i] = 0.0f;
                i += stride;
            }
        }
    }
}

static void mt_rc2lpc(const float *rc, float *lpc)
{
    float tmp1[12], tmp2[12];
    for (int i = 10; i >= 0; i--) tmp2[i + 1] = rc[i];
    tmp2[0] = 1.0f;
    for (int i = 0; i < 12; i++) {
        float x = -rc[11] * tmp2[11];
        for (int j = 10; j >= 0; j--) {
            x -= tmp2[j] * rc[j];
            tmp2[j + 1] = rc[j] * x + tmp2[j];
        }
        tmp1[i] = tmp2[0] = x;
        for (int j = 0; j < i; j++) x -= tmp1[i - 1 - j] * lpc[j];
        lpc[i] = x;
    }
}

static void mt_synthesis(SndMT *s, int offset, int blocks)
{
    float lpc[12], *hist = MT_HIST(s);
    float *ptr = &MT_FRAME(s)[offset];
    mt_rc2lpc(MT_RC(s), lpc);
    for (int b = 0; b < blocks; b++) {
        for (int j = 0; j < 12; j++) {
            float x = *ptr;
            int k;
            for (k = 0; k < j; k++) x += lpc[k] * hist[k - j + 12];
            for (; k < 12; k++) x += lpc[k] * hist[k - j];
            hist[11 - j] = x;
            *ptr++ = x;
        }
    }
}

static void mt_frame(SndMT *s)
{
    float rcd[12], exc_buf[5 + 108 + 5];
    float *exc = exc_buf + 5, *rc = MT_RC(s), *acb = MT_ACB(s);
    int idx = mt_bits(s, 6);
    rcd[0] = (utk_rc_table6[idx] - rc[0]) * 0.25f;
    int use_multipulse = idx < s->multipulse_thresh;
    for (int i = 1; i < 4; i++) rcd[i] = (utk_rc_table6[mt_bits(s, 6)] - rc[i]) * 0.25f;
    for (int i = 4; i < 12; i++) rcd[i] = (utk_rc_table5[mt_bits(s, 5)] - rc[i]) * 0.25f;
    /* 4 subframes of 108 samples, written into the frame that follows the codebook */
    for (int sub = 0; sub < 4; sub++) {
        int base = 216 + 108 * sub;
        int pitch = base - mt_bits(s, 8); /* index from the codebook start; may be negative */
        float pitch_gain = (float)mt_bits(s, 4) * (1.0f / 15.0f);
        float fixed_gain = MT_GAINS(s)[mt_bits(s, 6)];
        if (!s->reduced_bw) {
            mt_excitation(s, use_multipulse, exc, 1);
        } else {
            int off = mt_bits(s, 1), zero = mt_bits(s, 1);
            mt_excitation(s, use_multipulse, exc + off, 2);
            if (!zero) {
                for (int i = 0; i < 5; i++) {
                    exc_buf[i] = 0.0f;
                    exc[108 + i] = 0.0f;
                }
                for (int i = 0; i < 54; i++) {
                    float *p = exc + (1 - off) + 2 * i;
                    p[0] =
                        ((p[-5] + p[5]) * 0.018032679f - (p[-3] + p[3]) * 0.11459156f) + (p[-1] + p[1]) * 0.59738594f;
                }
                fixed_gain *= 0.5f;
            } else {
                for (int i = 0; i < 54; i++) exc[(1 - off) + 2 * i] = 0.0f;
            }
        }
        float *dst = acb + 324 + 108 * sub;
        for (int i = 0; i < 108; i++) dst[i] = exc[i] * fixed_gain + acb[pitch + i] * pitch_gain;
    }
    memmove(acb, acb + 432, 324 * sizeof(float));
    for (int b = 0; b < 4; b++) {
        for (int i = 0; i < 12; i++) rc[i] += rcd[i];
        mt_synthesis(s, b * 12, b == 3 ? 33 : 1);
    }
}

int snd_mt_decode(SndMT *s, float *out, int n) {
    int done = 0;
    while (done < n) {
        if (s->frame_left == 0) {
            if (s->ptr > s->end + 1) break;
            if (s->ptr >= s->end && s->bits_count <= 8) break;
            mt_frame(s);
            s->frame_left = 432;
            /* after the frame: byte-aligned; p = the last loaded byte */
            const uint8_t *p = s->ptr - 1;
            if (s->pcm_next) {
                if (p + 4 <= s->end) {
                    int offset = (int16_t)(p[0] << 8 | p[1]);
                    int count = (int16_t)(p[2] << 8 | p[3]);
                    const uint8_t *q = p + 4;
                    for (int k = 0; k < count && q + 2 <= s->end; k++, q += 2)
                        if (offset + k >= 0 && offset + k < 432)
                            MT_FRAME(s)[offset + k] = (float)(int16_t)(q[0] << 8 | q[1]);
                    p = p + 4 + 2 * count;
                }
                s->pcm_next = 0;
            }
            s->pcm_next = (p < s->end && *p == 0xEE);
            s->ptr = p + 1;
            mt_bits_start(s);
        }
        int k = n - done < s->frame_left ? n - done : s->frame_left;
        memcpy(out + done, MT_FRAME(s) + (432 - s->frame_left), (size_t)k * sizeof(float));
        s->frame_left -= k;
        done += k;
    }
    return done;
}

/* ------------------------------------------------------------------ EALayer3 v1 */
#define MINIMP3_FLOAT_OUTPUT
#define MINIMP3_IMPLEMENTATION
#include "../../third_party/minimp3/minimp3.h"

typedef struct {
    int part23, big_values, global_gain, sfc, ws;
    int block_type, mixed, table[3], subgain[3], r0, r1;
    int preflag, sfscale, c1table;
} L3Side;

typedef struct {
    int valid, version, sr_index, ch_mode, mode_ext, granule;
    int scfsi[2][4];
    L3Side side[2];
    /* main data, bit-packed */
    uint8_t main[4096];
    int main_bits;
    struct {
        int offset, count;
        int16_t pcm[2][1152];
    } ins; /* 0xEE insert after this granule */
} L3Granule;

struct SndL3 {
    int channels;
    mp3dec_t mp3;
    int skip;         /* samples still to drop at stream start (1105) */
    int skip_pending; /* the skip not yet accounted for in a block's granule count */
    /* pending granules of an MPEG-1 frame */
    L3Granule g[2];
    int ng;
    /* decoded interleaved frames */
    float *q;
    int qlen, qcap, qpos;
};

/* bit reader MSB first */
typedef struct {
    const uint8_t *p, *end;
    uint32_t acc;
    int n;
} L3Bits;
static uint32_t l3_get(L3Bits *b, int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) {
        if (b->n == 0) {
            b->acc = b->p < b->end ? *b->p : 0;
            b->p++;
            b->n = 8;
        }
        v = v << 1 | ((b->acc >> (b->n - 1)) & 1);
        b->n--;
    }
    return v;
}

static int l3_parse(L3Bits *b, L3Granule *g, int channels) {
    uint32_t h = l3_get(b, 8);
    g->version = h >> 6 & 3;
    g->sr_index = h >> 4 & 3;
    g->ch_mode = h >> 2 & 3;
    g->mode_ext = h & 3;
    int nch = g->ch_mode == 3 ? 1 : 2;
    if (nch != channels) return -1;
    int mpeg1 = g->version == 3;
    g->granule = (int)l3_get(b, 1);
    if (mpeg1 && g->granule == 1)
        for (int c = 0; c < nch; c++)
            for (int k = 0; k < 4; k++) g->scfsi[c][k] = (int)l3_get(b, 1);
    for (int c = 0; c < nch; c++) {
        L3Side *s = &g->side[c];
        memset(s, 0, sizeof *s);
        s->part23 = (int)l3_get(b, 12);
        s->big_values = (int)l3_get(b, 9);
        s->global_gain = (int)l3_get(b, 8);
        s->sfc = (int)l3_get(b, mpeg1 ? 4 : 9);
        s->ws = (int)l3_get(b, 1);
        if (s->ws) {
            s->block_type = (int)l3_get(b, 2);
            s->mixed = (int)l3_get(b, 1);
            s->table[0] = (int)l3_get(b, 5);
            s->table[1] = (int)l3_get(b, 5);
            for (int k = 0; k < 3; k++) s->subgain[k] = (int)l3_get(b, 3);
        } else {
            for (int k = 0; k < 3; k++) s->table[k] = (int)l3_get(b, 5);
            s->r0 = (int)l3_get(b, 4);
            s->r1 = (int)l3_get(b, 3);
        }
        if (mpeg1) s->preflag = (int)l3_get(b, 1);
        s->sfscale = (int)l3_get(b, 1);
        s->c1table = (int)l3_get(b, 1);
    }
    int bits = 0;
    for (int c = 0; c < nch; c++) bits += g->side[c].part23;
    if ((bits + 7) / 8 > (int)sizeof g->main) return -1;
    memset(g->main, 0, (size_t)(bits + 7) / 8);
    for (int i = 0; i < bits; i++)
        if (l3_get(b, 1)) g->main[i >> 3] |= (uint8_t)(0x80 >> (i & 7));
    g->main_bits = bits;
    b->n = 0; /* byte align */
    g->valid = 1;
    g->ins.count = 0;
    return 0;
}

typedef struct {
    uint8_t *p;
    int bit;
} L3W;
static void l3_put(L3W *w, uint32_t v, int n) {
    for (int i = n - 1; i >= 0; i--) {
        if ((v >> i) & 1) w->p[w->bit >> 3] |= (uint8_t)(0x80 >> (w->bit & 7));
        w->bit++;
    }
}

static const int l3_sr[4][4] = {
    { 11025, 12000, 8000, 0 }, { 0, 0, 0, 0 }, { 22050, 24000, 16000, 0 }, { 44100, 48000, 32000, 0 }
};
static const int l3_kbps[2][15] = { { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 },
                                    { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 } };

static void q_push(SndL3 *d, const float *pcm, int frames) {
    if (d->qpos > 0 && d->qpos == d->qlen) d->qpos = d->qlen = 0;
    if (d->qlen + frames > d->qcap) {
        if (d->qpos > 0) {
            memmove(d->q, d->q + (size_t)d->qpos * d->channels,
                    (size_t)(d->qlen - d->qpos) * d->channels * sizeof(float));
            d->qlen -= d->qpos;
            d->qpos = 0;
        }
        if (d->qlen + frames > d->qcap) {
            d->qcap = (d->qlen + frames) * 2;
            d->q = realloc(d->q, (size_t)d->qcap * d->channels * sizeof(float));
        }
    }
    memcpy(d->q + (size_t)d->qlen * d->channels, pcm, (size_t)frames * d->channels * sizeof(float));
    d->qlen += frames;
}

/* Builds and decodes one MPEG frame from n granules (2 for MPEG-1, 1 otherwise). */
static void l3_emit(SndL3 *d, L3Granule *g, int n) {
    int mpeg1 = g[0].version == 3, nch = d->channels;
    int side = mpeg1 ? (nch == 1 ? 17 : 32) : (nch == 1 ? 9 : 17);
    int bits = 0;
    for (int i = 0; i < n; i++) bits += g[i].main_bits;
    int need = 4 + side + (bits + 7) / 8;
    int sr = l3_sr[g[0].version][g[0].sr_index];
    int bri = 1, size = 0;
    for (; bri < 15; bri++) {
        int kb = l3_kbps[mpeg1][bri];
        size = mpeg1 ? 144000 * kb / sr : 72000 * kb / sr;
        if (size >= need) break;
    }
    int pad = 0;
    if (bri == 15) {
        bri = 14;
        size = mpeg1 ? 144000 * l3_kbps[1][14] / sr : 72000 * l3_kbps[0][14] / sr;
    }
    if (size < need) {
        pad = 0;
    } /* does not fit: truncated (not seen in the game data) */
    static uint8_t buf[2048 + 8];
    memset(buf, 0, (size_t)size + 8);
    L3W w = { buf, 0 };
    l3_put(&w, 0x7ff, 11);
    l3_put(&w, (uint32_t)g[0].version, 2);
    l3_put(&w, 1, 2); /* layer III */
    l3_put(&w, 1, 1); /* no CRC */
    l3_put(&w, (uint32_t)bri, 4);
    l3_put(&w, (uint32_t)g[0].sr_index, 2);
    l3_put(&w, (uint32_t)pad, 1);
    l3_put(&w, 0, 1);
    l3_put(&w, (uint32_t)g[0].ch_mode, 2);
    l3_put(&w, (uint32_t)g[0].mode_ext, 2);
    l3_put(&w, 0, 1);
    l3_put(&w, 1, 1);
    l3_put(&w, 0, 2);
    /* side info */
    l3_put(&w, 0, mpeg1 ? 9 : 8); /* main_data_begin: no reservoir */
    l3_put(&w, 0, mpeg1 ? (nch == 1 ? 5 : 3) : (nch == 1 ? 1 : 2));
    if (mpeg1)
        for (int c = 0; c < nch; c++)
            for (int k = 0; k < 4; k++) l3_put(&w, (uint32_t)(n == 2 ? g[1].scfsi[c][k] : 0), 1);
    for (int i = 0; i < n; i++)
        for (int c = 0; c < nch; c++) {
            const L3Side *s = &g[i].side[c];
            l3_put(&w, (uint32_t)s->part23, 12);
            l3_put(&w, (uint32_t)s->big_values, 9);
            l3_put(&w, (uint32_t)s->global_gain, 8);
            l3_put(&w, (uint32_t)s->sfc, mpeg1 ? 4 : 9);
            l3_put(&w, (uint32_t)s->ws, 1);
            if (s->ws) {
                l3_put(&w, (uint32_t)s->block_type, 2);
                l3_put(&w, (uint32_t)s->mixed, 1);
                l3_put(&w, (uint32_t)s->table[0], 5);
                l3_put(&w, (uint32_t)s->table[1], 5);
                for (int k = 0; k < 3; k++) l3_put(&w, (uint32_t)s->subgain[k], 3);
            } else {
                for (int k = 0; k < 3; k++) l3_put(&w, (uint32_t)s->table[k], 5);
                l3_put(&w, (uint32_t)s->r0, 4);
                l3_put(&w, (uint32_t)s->r1, 3);
            }
            if (mpeg1) l3_put(&w, (uint32_t)s->preflag, 1);
            l3_put(&w, (uint32_t)s->sfscale, 1);
            l3_put(&w, (uint32_t)s->c1table, 1);
        }
    for (int i = 0; i < n; i++)
        for (int k = 0; k < g[i].main_bits && (w.bit >> 3) < size; k++)
            l3_put(&w, (uint32_t)(g[i].main[k >> 3] >> (7 - (k & 7))) & 1, 1);
    /* a copy of the header after the frame lets minimp3 accept a single frame */
    memcpy(buf + size, buf, 4);
    float pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    mp3dec_frame_info_t info;
    int ns = mp3dec_decode_frame(&d->mp3, buf, size + 4, pcm, &info);
    if (ns <= 0) {
        ns = 576 * n;
        memset(pcm, 0, (size_t)ns * nch * sizeof(float));
    }
    for (int i = 0; i < ns * nch; i++) pcm[i] *= 32768.0f;
    /* 0xEE PCM inserts into each granule's output (at granule_samples - offset) */
    for (int i = 0; i < n && i * 576 < ns; i++) {
        if (!g[i].ins.count) continue;
        int at = 576 - g[i].ins.offset;
        for (int k = 0; k < g[i].ins.count; k++) {
            int s = at + k;
            if (s < 0 || s >= 576) continue;
            for (int c = 0; c < nch; c++) pcm[(i * 576 + s) * nch + c] = (float)g[i].ins.pcm[c][k];
        }
    }
    int off = 0;
    if (d->skip > 0) {
        off = d->skip < ns ? d->skip : ns;
        d->skip -= off;
    }
    if (ns > off) q_push(d, pcm + off * nch, ns - off);
}

SndL3 *snd_l3_new(int channels) {
    SndL3 *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->channels = channels;
    snd_l3_reset(d);
    return d;
}
void snd_l3_free(SndL3 *d) {
    if (d) {
        free(d->q);
        free(d);
    }
}
void snd_l3_reset(SndL3 *d) {
    mp3dec_init(&d->mp3);
    d->skip = d->skip_pending = 1105;
    d->ng = 0;
    d->qlen = d->qpos = 0;
}

int snd_l3_feed(SndL3 *d, const uint8_t *data, size_t len, uint32_t samples) {
    const uint8_t *p = data, *end = data + len;
    /* the engine decodes granules only as the block's samples are requested: bytes after
     * the last needed granule are padding */
    int granules = (int)((samples + (uint32_t)d->skip_pending + 575) / 576);
    d->skip_pending = 0;
    while (p + 1 < end && granules-- > 0) {
        L3Bits b = { p + 1, end, 0, 0 }; /* marker byte, then the frame */
        L3Granule *g = &d->g[d->ng];
        if (l3_parse(&b, g, d->channels) < 0) return -1;
        p = b.p;
        if (p < end && *p == 0xEE && p + 5 <= end) { /* PCM insert for this granule */
            int offset = (int16_t)(p[1] << 8 | p[2]), count = (int16_t)(p[3] << 8 | p[4]);
            const uint8_t *q = p + 5;
            if (count > 576) count = 576;
            g->ins.offset = offset;
            g->ins.count = count;
            for (int k = 0; k < count; k++)
                for (int c = 0; c < d->channels; c++, q += 2)
                    g->ins.pcm[c][k] = q + 2 <= end ? (int16_t)(q[0] << 8 | q[1]) : 0;
            p = q;
        }
        int mpeg1 = g->version == 3;
        if (!mpeg1) {
            l3_emit(d, d->g, 1);
            d->ng = 0;
            continue;
        }
        if (g->granule == 0) {
            if (d->ng == 1) {
                d->ng = 0;
                d->g[0] = *g;
            } /* restart a pair */
            d->ng = 1;
            if (g != &d->g[0]) d->g[0] = *g;
        } else {
            if (d->ng == 0) { /* lone second granule */
                d->g[1] = *g;
                memset(&d->g[0], 0, sizeof d->g[0]);
                d->g[0].version = g->version;
                d->g[0].sr_index = g->sr_index;
                d->g[0].ch_mode = g->ch_mode;
                d->g[0].mode_ext = g->mode_ext;
            }
            l3_emit(d, d->g, 2);
            d->ng = 0;
        }
    }
    return 0;
}

int snd_l3_available(const SndL3 *d) {
    return d->qlen - d->qpos;
}
int snd_l3_read(SndL3 *d, float *out, int n) {
    int k = d->qlen - d->qpos;
    if (k > n) k = n;
    memcpy(out, d->q + (size_t)d->qpos * d->channels, (size_t)k * d->channels * sizeof(float));
    d->qpos += k;
    return k;
}
