/* Host check of port/src/render/eagl_water.c against tools/water.py (the same cameras and steps; compare the outputs):
 *   cc -O1 -I port/src tools/watertest.c port/src/render/eagl_water.c -lm -o /tmp/watertest && /tmp/watertest > /tmp/wc.txt
 *   python3 tools/water.py > /tmp/wp.txt && diff /tmp/wc.txt /tmp/wp.txt */
#include <stdio.h>
#include <math.h>
#include "render/eagl_water.h"

static const struct { float p[3], f[3], z; } CAMS[] = {
    { { 10.0f, -4.0f, 1.7f }, { 0.6f, 0.8f, 0.0f }, -12.52f },
    { { -3.5f, 20.25f, 2.4f }, { -0.3f, -0.9f, -0.3162278f }, 0.0f },
    { { 594.0f, 625.0f, 0.3f }, { 0.0f, 0.98f, 0.199f }, -1.43f },
    { { 1.0f, 1.0f, -0.5f }, { 1.0f, 0.0f, 0.0f }, 0.0f },
};
static float z6(float x) { return fabsf(x) > 1e-6f ? x : 0.0f; }

int main(void) {
    static EaglWater w;
    eagl_water_init(&w); eagl_water_level(&w);
    for (int i = 0; i < 4; i++) {
        EaglWaterCam c = { { CAMS[i].p[0], CAMS[i].p[1], CAMS[i].p[2] }, { CAMS[i].f[0], CAMS[i].f[1], CAMS[i].f[2] },
                           0.767327f, 0.434812f, 0, 0, 960, 544, 960, 544 };
        int first = !w.built;
        eagl_water_draw_setup(&w, &c, CAMS[i].z);
        if (first) {
            printf("grid %d verts %d quads\n", w.nvert, w.nquad);
            static const int K[] = { 0, 1, 28, 29, 500, 1536, 1565 };
            for (int k = 0; k < 7; k++) printf("v%d %.6g %.6g %.6g\n", K[k], w.vert[K[k] * 4], w.vert[K[k] * 4 + 2], w.vert[K[k] * 4 + 3]);
            const uint16_t *q = w.quad, *l = w.quad + (w.nquad - 1) * 4;
            printf("q0 %d %d %d %d  qlast %d %d %d %d\n", q[0], q[1], q[2], q[3], l[0], l[1], l[2], l[3]);
        }
        printf("cam%d vp %.6g %.6g %.6g %.6g\n", i, w.vp_adjust[0], w.vp_adjust[1], w.vp_adjust[2], w.vp_adjust[3]);
        printf("cam%d eye %.6g %.6g %.6g %.6g\n", i, w.eye[0], w.eye[1], w.eye[2], w.eye[3]);
        const char *nm[3] = { "world", "mat", "tex" }; const float *M[3] = { w.mat_world, w.mat, w.tex_mat };
        for (int m = 0; m < 3; m++) {
            printf("cam%d %s", i, nm[m]);
            for (int k = 0; k < 16; k++) printf(" %.5g", z6(M[m][k]));
            printf("\n");
        }
        printf("cam%d bump %.6g %.6g %.6g %.6g\n", i, w.bump1[0], w.bump1[1], w.bump1[2], w.bump1[3]);
    }
    for (int k = 0; k < 130; k++) {
        float vb = k < 70 ? 1.0f : (float[]){ 2.0f, 3.5f, 1.0f }[(k - 70) % 3];
        eagl_water_step(&w, vb);
        if (k % 7 == 0) printf("noise %d t %.6g frame %d\n", k, w.t, w.frame);
    }
    return 0;
}
