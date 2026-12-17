/* The engine's motion blur and the Viper stun's screen tint
 * (the player's render node +0x1260, bucket 0x21). */
#ifndef EAGL_MBLUR_H
#define EAGL_MBLUR_H
#include <stdint.h>

typedef struct {
    float amt;                   /* the blend amount */
    float shown;                 /* the amount as the step found it (no reader) */
    float timer;
    float rate;                  /* per v-blank */
    float target, in, out, hold; /* / 68 / 6c / 70 */
    int state;                   /* 0 off, 1 ramp in, 2 hold, 3 ramp out */
    uint8_t hide;                /* the world was not updated this frame */
} EaglMBlur;

void eagl_mblur_start(EaglMBlur *b, float amount, float in, float out, float hold);
void eagl_mblur_step(EaglMBlur *b, float vb);     /* once a frame, before the world update */
void eagl_mblur_off(EaglMBlur *b);
void eagl_mblur_hide(EaglMBlur *b);               /* a frame without the world update */
float eagl_mblur_pass_amount(const EaglMBlur *b);
/* the pass: 1 and the constant alpha (int)(a x 255) when 0.1 < a <= 1 */
int eagl_mblur_pass_alpha(const EaglMBlur *b, int *alpha);
/* the player's post-physics block: the tint's intensity +0x12e4 from the stun
 * +0x204, the node on with the Viper flag +0x11d1; the blur (0.4, vb, 0, 180) started over a Viper stun once the
 * last one is over, off without it. Returns the intensity. */
float eagl_mblur_viper_post(EaglMBlur *b, int viper, float stun_vb, float vb);
/* colour: (255 - c) x a x intensity / 255 x 0.5 per channel (x87, double precision, truncated); returns
 * 0xffRRGGBB */
uint32_t eagl_viper_tint_argb(const uint8_t c[4], float intensity);
#endif
