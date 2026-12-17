/* The audio output stage.
 *
 * The Xbox has no limiter or compressor in this chain: the output saturates. Two places clip:
 *   1. SndLib's software mix (MicroTalk / EA-XA bank sounds, every stream, the music, the movie
 *      soundtracks) sums its voices into float channel buses; each bus goes out through its output node
 *      (no node chained after it) into a 16-bit 6-channel DirectSound buffer, played as one
 *      hardware voice at 0 dB to the speaker bins.
 *   2. The VP (hardware) sums that buffer and the hardware voices (the Xbox ADPCM bank sounds) into 24-bit mix bins.
 *      The GP's effects image (decrypted by DirectSound) adds only the I3DL2 reverb return through the
 *      crosstalk (silent: no hardware voice opens a send) and its kernel DMAs bins 0..5 to the output
 *      FIFO as they are (24-bit LSB). The 16-bit output keeps their top 16 bits.
 */
#ifndef SND_OUT_H
#define SND_OUT_H
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "audio/snd_codec.h"

/* SndLib's voice pools (2, = { 0x420 hardware, 0x24 software }) searched
 * with the sound's mask: the PT header's tag 0x8c, 4 for a GSTR header. The first
 * pool that fits is used: with 0x400 the hardware voices [0), with 4 the software mix.
 * Returns 1 hardware, 0 software, -1 none (SndLib plays nothing). Campaign data: Xbox ADPCM 0x400 / 0x420 (6,887
 * bank sounds); MicroTalk / EA-XA 4 / 0x24 (4,915 bank sounds, 12,465 Str.ast streams); the music and the movies GSTR.
 */
static inline int snd_pool_hw(const SndHeader *h) {
    static const uint16_t pool[2] = { 0x420, 0x24 };
    uint32_t m = h->gstr ? 4u : (h->flags & 0xffffu);
    for (int k = 0; k < 2; k++) {
        uint32_t a = pool[k] & 0x70cu, b = pool[k] & 0x60u;
        if ((m & 0x70cu) != 0) {
            a &= m;
            if (!a) continue;
        }
        if ((m & 0x60u) != 0) {
            b &= m;
            if (!b) continue;
        }
        uint32_t r = a | b;
        if (!r) continue;
        return (r & 0x400u) ? 1 : (r & 4u) ? 0 : -1;
    }
    return -1;
}

/* itself, as SndLib's sample start and stream start call it: the pools are tried from
 * *k on, and a start whose voices can't be allocated in one (< 0) asks for the next one. Returns the bits
 * the mask and the pool share (0 = no pool left); *k is left after the pool returned. (In the campaign no mask fits
 * both pools: a sound has one pool, and a failed allocation is final.) */
static inline uint32_t snd_pool_next(const SndHeader *h, int *k) {
    static const uint16_t pool[2] = { 0x420, 0x24 };
    uint32_t m = h->gstr ? 4u : (h->flags & 0xffffu);
    while (*k < 2) {
        uint32_t c = pool[*k], r = c & 0x70cu;
        if ((m & 0x70cu) != 0) {
            r &= m;
            if (!r) {
                (*k)++;
                continue;
            }
        }
        c &= 0x60u;
        if ((m & 0x60u) != 0) {
            uint32_t d = m & c;
            r |= d;
            if (!d) {
                (*k)++;
                continue;
            }
        } else
            r |= c;
        (*k)++;
        if (r) return r;
    }
    return 0;
}

/* per sample: the float + 12582912.0 (1.5 x 2^23, in single: round to nearest even), the low 20 bits of
 * the sum as the sample; 0x8000..saturate (below 0x80000 to 32767, else to -32768). Past 2^19 the low bits
 * wrap (a bus of 524288 or more gives -32768), as on the Xbox. */
static inline int16_t snd_soft_s16(float x) {
    float t = x + 12582912.0f;
    uint32_t u;
    memcpy(&u, &t, 4);
    u &= 0xfffffu;
    if (u > 0x7fffu && u < 0xf8000u) u = ((u < 0x80000u) ? 0xffffu : 0u) - 0x8000u;
    return (int16_t)(uint16_t)u;
}

/* The software mix's de-click. A software voice that stops, by any path (an explicit stop, voice
 * stealing, stop-all:; its end), leaves its last output sample (pre-gain, +0x3c, kept;
 * 0 at its start) times its current gain (+4) in its channel's residual (SSE gain x last + res).
 * The next render block ramps each channel's residual into its cleared bus over 16 samples, x (16 - k) / 17
 * (res x c[k] + bus[k], the table), before any voice, and clears it. A voice that runs
 * out of data mid-block is zero-padded by the resampler and freed in the next block, so it leaves 0. */
static const uint32_t SND_DECLICK_BITS[16] = { 0x3f70f0f1, 0x3f61e1e2, 0x3f52d2d3, 0x3f43c3c4, 0x3f34b4b5, 0x3f25a5a6,
                                               0x3f169697, 0x3f078788, 0x3ef0f0f1, 0x3ed2d2d3, 0x3eb4b4b5, 0x3e969697,
                                               0x3e70f0f1, 0x3e34b4b5, 0x3df0f0f1, 0x3d70f0f1 };
static inline void snd_declick_add(float *res, float gain, float last) {
    *res = gain * last + *res;
}
/* the ramp into a bus of n frames, `stride` floats apart (writes all 16: past a short block they are lost) */
static inline void snd_declick_ramp(float *res, float *bus, int stride, int n) {
    if (*res == 0.0f) return; /* only a residual that compares unequal to 0 */
    for (int k = 0; k < 16 && k < n; k++) {
        float c;
        memcpy(&c, &SND_DECLICK_BITS[k], 4);
        bus[k * stride] = *res * c + bus[k * stride];
    }
    *res = 0.0f;
}

/* The hardware sum to 16 bits: saturated at the 24-bit bins' full scale, then their top 16 bits (floor). */
static inline int16_t snd_out_s16(float x) {
    if (!(x < 32767.0f)) return x != x ? 0 : 32767;
    if (x <= -32768.0f) return -32768;
    return (int16_t)floorf(x);
}

/* The output stage over n samples: out = snd_out_s16(hw + snd_soft_s16(sw)), as floats. */
static inline void snd_out_stage_c(const float *hw, const float *sw, float *out, int n) {
    for (int i = 0; i < n; i++) out[i] = (float)snd_out_s16(hw[i] + (float)snd_soft_s16(sw[i]));
}
#ifdef __ARM_NEON
#include <arm_neon.h>
/* (GERA) the same values, four at a time: the sum's low 20 bits are a signed
 * number (from 0x80000 up: negative), so snd_soft_s16's clamp is a saturating narrow; the floor is the truncation less
 * 1 where it came out above; a NaN converts to 0 and the saturation ends at the same values as snd_out_s16's. */
static inline void snd_out_stage(const float *hw, const float *sw, float *out, int n) {
    const float32x4_t bias = vdupq_n_f32(12582912.0f);
    int i = 0;
    for (; i + 4 <= n; i += 4) {
        int32x4_t u = vreinterpretq_s32_f32(vaddq_f32(vld1q_f32(sw + i), bias));
        u = vshrq_n_s32(vshlq_n_s32(u, 12), 12);
        float32x4_t x = vaddq_f32(vld1q_f32(hw + i), vcvtq_f32_s32(vmovl_s16(vqmovn_s32(u))));
        int32x4_t t = vcvtq_s32_f32(x);
        t = vqaddq_s32(t, vreinterpretq_s32_u32(vcgtq_f32(vcvtq_f32_s32(t), x)));
        vst1q_f32(out + i, vcvtq_f32_s32(vmovl_s16(vqmovn_s32(t))));
    }
    snd_out_stage_c(hw + i, sw + i, out + i, n - i);
}
#else
#define snd_out_stage snd_out_stage_c
#endif
#endif
