/* Object motion files (.mvd), the mover that plays them and the camera FOV tracks (.fvd). Original GERA code; see
 * eagl_mvd.h. */
#include "world/eagl_mvd.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "core/bytes.h"

/* a 16-bit value (sign-extended) to a float's bits, exactly as the integer code builds them */
static float half16_to_float(int16_t s, uint32_t bias) {
    uint32_t u = (uint32_t)(int32_t)s;
    uint32_t r = (((u & 0xffff8000u) << 15 | (u & 0x7ffu)) << 1) | (((u & 0x7fffu) + bias * 0x800u) * 0x1000u);
    float f;
    memcpy(&f, &r, 4);
    return f;
}
int eagl_mvd_load(EaglMvd *m, const uint8_t *b, uint32_t size) {
    memset(m, 0, sizeof(*m));
    if (!b || size < 0x10) return -1;
    m->period = (int)rd32(b + 4);
    m->count = (int)rd32(b + 8);
    m->cumulative = b[0xc] != 0;
    m->kind = b[0xd];
    m->bias = m->kind == 1 ? 0x7b : b[0xe]; /* (+0x18) */
    int ks = m->kind == 0 ? 0x20 : 0xe;
    if (m->count <= 0 || 0x10u + (uint64_t)ks * (uint32_t)m->count > size) {
        m->count = 0;
        return -2;
    }
    m->pos = malloc((size_t)m->count * 12);
    m->rot = malloc((size_t)m->count * 16);
    if (!m->pos || !m->rot) {
        eagl_mvd_free(m);
        return -3;
    }
    float sx = 0, sy = 0, sz = 0;
    for (int i = 0; i < m->count; i++) {
        const uint8_t *k = b + 0x10 + (size_t)ks * i;
        float *p = m->pos + 3 * i, *q = m->rot + 4 * i;
        if (m->kind == 0) {
            p[0] = read_float(k);
            p[1] = read_float(k + 4);
            p[2] = read_float(k + 8);
            if (m->cumulative) {
                sx += p[0];
                sy += p[1];
                sz += p[2];
                p[0] = sx;
                p[1] = sy;
                p[2] = sz;
            }
            for (int c = 0; c < 4; c++) q[c] = read_float(k + 0x10 + 4 * c);
        } else {
            int16_t s[7];
            memcpy(s, k, 14);
            for (int c = 0; c < 3; c++) p[c] = half16_to_float(s[c], (uint32_t)m->bias);
            for (int c = 0; c < 4; c++) q[c] = half16_to_float(s[3 + c], 0x6fu);           /* 0x6f x 0x800 */
            float l = 1.0f / sqrtf(q[3] * q[3] + q[2] * q[2] + q[1] * q[1] + q[0] * q[0]);
            q[1] *= l;
            q[2] *= l;
            q[3] *= l;
            q[0] *= l;
        }
    }
    return 0;
}
void eagl_mvd_free(EaglMvd *m) {
    free(m->pos);
    free(m->rot);
    memset(m, 0, sizeof(*m));
}
void eagl_mvd_quat_matrix(const float q[4], float M[16]) {
    float w = q[0], x = q[1], y = q[2], z = q[3];
    float yw2 = y * w * 2.0f, zy2 = z * y * 2.0f, xx2 = x * x * 2.0f, zx2 = z * x * 2.0f, yx2 = y * x * 2.0f;
    float zw2 = z * w * 2.0f, wx2 = w * x * 2.0f, zz2 = z * z * 2.0f, yy2 = y * y * 2.0f;
    M[0] = 1.0f - (zz2 + yy2);
    M[1] = yx2 - zw2;
    M[2] = yw2 + zx2;
    M[3] = 0;
    M[4] = zw2 + yx2;
    M[5] = 1.0f - (zz2 + xx2);
    M[6] = zy2 - wx2;
    M[7] = 0;
    M[8] = zx2 - yw2;
    M[9] = wx2 + zy2;
    M[10] = 1.0f - (yy2 + xx2);
    M[11] = 0;
    M[12] = M[13] = M[14] = 0;
    M[15] = 1;
}

void eagl_mover_set(EaglMover *v, const EaglMvd *m) { /* (+0x1a0 is 0: no speed rescale) */
    v->m = m && m->count > 0 ? m : NULL;
    v->count = v->m ? m->count : 0;
    v->period = v->m ? (float)m->period : 0.0f;
    v->cumul = v->m ? m->cumulative : 0;
    v->key = 0;
    v->end = 0;
    v->moving = 0;
}
/* SSE, with the square roots and the normalisation on the x87 (double here) */
void eagl_quat_from_matrix(const float M[16], float q[4]) {
    float t = (M[5] + M[0]) + M[10];
    if (t > 0.0f) {
        double sd = sqrt((double)t + 1.0);
        float s = (float)sd, h = 0.5f / s;
        q[0] = (float)(sd * 0.5);
        q[1] = (M[9] - M[6]) * h;
        q[2] = (M[2] - M[8]) * h;
        q[3] = (M[4] - M[1]) * h;
    } else {
        static const int nx[3] = { 1, 2, 0 };
        int i = M[5] > M[0] ? 1 : 0;
        if (M[10] > M[i * 5]) i = 2;
        int j = nx[i], k = nx[j];
        float s = (float)sqrt((((double)M[i * 5] - M[j * 5]) - M[k * 5]) + 1.0), h = 0.5f / s;
        q[1 + i] = (float)((double)s * 0.5);
        q[1 + j] = (M[i + 4 * j] + M[j + 4 * i]) * h;
        q[1 + k] = (M[i + 4 * k] + M[k + 4 * i]) * h;
        q[0] = (M[j + 4 * k] - M[k + 4 * j]) * h;
    }
    double w = q[0], x = q[1], y = q[2], z = q[3];
    double l = 1.0 / sqrt(((w * w + x * x) + y * y) + z * z);
    q[1] = (float)(l * q[1]);
    q[2] = (float)(l * q[2]);
    q[3] = (float)(l * q[3]);
    q[0] = (float)(l * q[0]);
}
/* (this the quaternion): o = v x the rows of matrix */
void eagl_quat_rotate(const float q[4], const float v[3], float o[3]) {
    float w = q[0], x = q[1], y = q[2], z = q[3];
    float xx2 = x * x * 2.0f, zx2 = z * x * 2.0f, wx2 = w * x * 2.0f, zw2 = z * w * 2.0f, yx2 = y * x * 2.0f;
    float zy2 = z * y * 2.0f, yw2 = y * w * 2.0f, zz2 = z * z * 2.0f, yy2 = y * y * 2.0f;
    float a = zz2 + xx2, b = zz2 + yy2, c = yy2 + xx2;
    float o0 = ((1.0f - b) * v[0] + (zx2 - yw2) * v[2]) + (zw2 + yx2) * v[1];
    float o1 = ((1.0f - a) * v[1] + (yx2 - zw2) * v[0]) + (wx2 + zy2) * v[2];
    float o2 = ((1.0f - c) * v[2] + (zy2 - wx2) * v[1]) + (yw2 + zx2) * v[0];
    o[0] = o0;
    o[1] = o1;
    o[2] = o2;
}
/* (this a, the argument b by value): the Hamilton product a b into a */
void eagl_quat_mul(float a[4], const float b[4]) {
    float a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3];
    a[0] = b[0] * a0 - ((a1 * b[1] + a2 * b[2]) + a3 * b[3]);
    a[1] = ((a2 * b[3] - a3 * b[2]) + a1 * b[0]) + b[1] * a0;
    a[2] = ((a3 * b[1] - a1 * b[3]) + a2 * b[0]) + b[2] * a0;
    a[3] = ((a1 * b[2] - a2 * b[1]) + a3 * b[0]) + b[3] * a0;
}
void eagl_mover_place(EaglMover *v, const float M[16]) {
    eagl_quat_from_matrix(M, v->base_q);
    v->base_p[0] = M[12];
    v->base_p[1] = M[13];
    v->base_p[2] = M[14];
}
void eagl_mover_play(EaglMover *v, int start, int end, int msg, int cumtrans, int prel, const float M[16], int owner,
                     int *has_pose) {
    *has_pose = 0;
    if (v->m) {
        if (start < 0) start = 0;
        if (start >= v->count) start = v->count - 1;
        if (end < 0) end = 0;
        if (end >= v->count) end = v->count;
        v->end = end;
        v->msg = msg;
        v->key = start;
        if (!v->owner)
            v->prel = 0; /* +0xa0 not set yet: bit 5 cleared, no base taken */
        else {
            v->prel = !v->cumul && prel;
            if (cumtrans) eagl_mover_place(v, M); /* into +0xd0, the translation into +0xc0 */
        }
        if (!v->cumul) { /* the object on the start key */
            memcpy(v->rot, v->m->rot + 4 * v->key, 16);
            memcpy(v->pos, v->m->pos + 3 * v->key, 12);
            *has_pose = 1;
        }
        v->moving = 1;
    }
    if (owner) v->owner = 1; /* +0xa0 = the object's script, after the play */
}
void eagl_mover_pause(EaglMover *v) {
    v->moving = 0;
}
void eagl_mover_resume(EaglMover *v) {
    v->moving = 1;
}
/* (q1 the next key, q2 the current one; t weighs q1); acos is the CRT's */
static void slerp(const float a[4], const float b[4], float t, float o[4]) {
    float d = b[0] * a[0] + b[3] * a[3] + b[2] * a[2] + b[1] * a[1];
    float q[4];
    if (0.0f <= d)
        memcpy(q, b, 16);
    else {
        d = 0.0f - d;
        for (int c = 0; c < 4; c++) q[c] = 0.0f - b[c];
    }
    float wa, wb;
    if (1.0f - d <= 0.0005f) {
        wa = 1.0f - t;
        wb = t;
    } else {
        double th = acos((double)d), s = sin(th);
        wa = (float)(sin((1.0 - (double)t) * th) * (1.0 / s));
        wb = (float)(sin(th * (double)t) * (1.0 / s));
    }
    for (int c = 0; c < 4; c++) o[c] = q[c] * wb + wa * a[c];
}
int eagl_mover_step(EaglMover *v, float vb, const float *player, int *done, int *looped) {
    *done = *looped = 0;
    if (!v->m || !v->moving || v->count == 0 || v->period == 0.0f) return 0;
    v->t += vb;
    while (v->period <= v->t) {
        v->t -= v->period;
        v->key++;
    }
    int next = v->key + 1;
    if (v->end == 0) { /* loop */
        int k = v->key % v->count;
        if (k != v->key) {
            v->key = k;
            *looped = 1;
        }
        next %= v->count;
    } else {
        if (next >= v->end) next = v->end - 1;
        if (v->key >= v->end) {
            /* +0x1a0 = 0, bit 1 cleared */
            v->key = v->end - 1;
            v->moving = 0;
            if (v->msg != -1) *done = 1;
        }
    }
    float f = v->t / v->period;
    if (!(0.0f <= f))
        f = 0.0f;
    else if (f > 1.0f)
        f = 1.0f;
    const float *a = v->m->pos + 3 * v->key, *b = v->m->pos + 3 * next;
    for (int c = 0; c < 3; c++) v->pos[c] = (b[c] - a[c]) * f + a[c];
    slerp(v->m->rot + 4 * v->key, v->m->rot + 4 * next, f, v->rot);
    if (v->prel && !v->cumul && player) { /* player 0's position */
        v->pos[0] = v->pos[0] + player[0];
        v->pos[1] = player[1] + v->pos[1];
        v->pos[2] = player[2] + v->pos[2];
    }
    memcpy(v->tpos, v->pos, 12); /* +0x190 */
    /* from key 0, turned and moved onto the base */
    if (v->cumul) {
        float d[3] = { v->pos[0] - v->m->pos[0], v->pos[1] - v->m->pos[1], v->pos[2] - v->m->pos[2] };
        eagl_quat_rotate(v->base_q, d, d);
        v->pos[0] = v->base_p[0] + d[0];
        v->pos[1] = v->base_p[1] + d[1];
        v->pos[2] = v->base_p[2] + d[2];
        eagl_quat_mul(v->rot, v->base_q); /* +0x174 = slerp x base */
    }
    return 1;
}

void eagl_fvd_start(EaglFvd *f, const uint8_t *b, uint32_t size) { /* then */
    if (!b || size < 8) return;                                    /* not found: the track is left as it was */
    uint32_t n = rd32(b + 4);
    if (8u + 12ull * n > size) n = (size - 8) / 12;
    f->b = b + 8;
    f->n = n;
    /* +8 = the first record, +1 = 0 */
    f->cur = n ? 0 : -1;
    f->paused = 0;
    if (f->cur >= 0) f->active = 1;
}
static void fvd_advance(EaglFvd *f) {
    float t = f->t;
    while (0.0f < t && f->cur >= 0) {
        t = f->t - read_float(f->b + 12 * (uint32_t)f->cur + 4);
        f->t = t;
        f->cur = f->cur + 1 < (int)f->n ? f->cur + 1 : -1;
    }
    f->active = f->cur >= 0 && f->active;
    f->t = 0.0f;
}
int eagl_fvd_step(EaglFvd *f, float vb, float *fov) {
    if (!f->active) return 0;
    float v = 70.0f;
    if (f->cur < 0)
        f->active = 0;
    else {
        if (!f->paused) f->t += vb;
        const uint8_t *r = f->b + 12 * (uint32_t)f->cur;
        v = read_float(r);
        if (read_float(r + 4) <= f->t) fvd_advance(f);
    }
    *fov = v;
    return 1;
}
