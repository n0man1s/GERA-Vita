/* Built with -ffp-contract=off (CMakeLists.txt): the SSE single-precision steps one rounding each, as the original. */
#include "render/eagl_mblur.h"

void eagl_mblur_start(EaglMBlur *b, float a, float in, float out, float hold) {
    b->target = a;
    b->in = in;
    b->out = out;
    b->hold = hold;
    b->amt = 0.0f;
    b->state = 1;
    b->timer = in;
    b->rate = in != 0.0f ? a / in : a; /* "not equal" includes a NaN */
    if (hold != 0.0f || out != 0.0f) return;
    if (a != 0.0f) {
        b->rate = a / in;
        return;
    }
    b->state = 0;
    b->timer = 0.0f;
    b->rate = 0.0f;
}

void eagl_mblur_step(EaglMBlur *b, float vb) {
    b->hide = 0;
    if (b->amt > 1.0f)
        b->amt = 1.0f; /* (a NaN is not above) */
    else if (0.0f > b->amt)
        b->amt = 0.0f; /* (a NaN stays) */
    b->shown = b->amt;
    switch (b->state) {
        case 1:
            b->amt = b->rate * vb + b->amt;
            if (!(b->amt >= b->target)) return; /* below, or a NaN */
            b->state = 2;
            b->timer = b->hold;
            b->rate = 0.0f;
            b->amt = b->target;
            if (b->hold == 0.0f && b->out == 0.0f) b->state = 0;
            return;
        case 2:
            b->timer = b->timer - vb;
            if (!(0.0f >= b->timer)) return; /* 0 < timer, or a NaN */
            b->state = 3;
            b->timer = b->out;
            b->rate = b->out != 0.0f ? 0.0f - b->target / b->out : 0.0f - b->target;
            return;
        case 3:
            b->amt = b->rate * vb + b->amt;
            if (0.0f > b->amt) b->state = 0; /* the negative amount is clamped by the next step */
            return;
        default: return;
    }
}

void eagl_mblur_off(EaglMBlur *b) {
    b->state = 0;
    b->amt = 0.0f;
}
void eagl_mblur_hide(EaglMBlur *b) {
    b->hide = 1;
}
float eagl_mblur_pass_amount(const EaglMBlur *b) {
    return b->hide ? 0.0f : b->amt;
}

int eagl_mblur_pass_alpha(const EaglMBlur *b, int *alpha) {
    float a = eagl_mblur_pass_amount(b);
    if (!(a > 0.1f)) return 0;         /* against 0.1f; a NaN skips */
    if (1.0f < a) return 0;
    *alpha = (int)((double)a * 255.0); /* x 255 in double, truncated */
    return 1;
}

float eagl_mblur_viper_post(EaglMBlur *b, int viper, float stun_vb, float vb) {
    float i = 180.0f > stun_vb ? stun_vb * 0x1.6c16c2p-8f : 1.0f; /* 180, 1/180, else 1 */
    i = i * 0.5f;
    if (!viper) eagl_mblur_off(b);
    /* (a NaN skips); 0.4, 180 */
    else if (b->amt <= 0.0f)
        eagl_mblur_start(b, 0x1.99999ap-2f, vb, 0.0f, 180.0f);
    return i;
}

uint32_t eagl_viper_tint_argb(const uint8_t c[4], float intensity) {
    double k = (double)c[3] * (double)intensity;                     /* a x intensity (+0x84), in double */
    k = k * (double)0x1.010102p-8f;                                  /* 1/255 */
    k = k * 0.5;
    uint32_t r = (uint32_t)(int)((double)(255 - c[0]) * k), g = (uint32_t)(int)((double)(255 - c[1]) * k),
             bl = (uint32_t)(int)((double)(255 - c[2]) * k);
    return ((((r | 0xffffff00u) << 8) | (g & 0xffu)) << 8) | (bl & 0xffu);
}
