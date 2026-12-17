/* Host check of the particle system (port/src/particle/eagl_part.c) against tools/particle.py: every PARTICLE definition
 * of a level created alone at a fixed matrix, 120 frames of 2 v-blanks, a hash of each frame's quads.
 *   cc -O1 -Iport/src -o parttest tools/parttest.c port/src/particle/eagl_part.c port/src/particle/eagl_mpart.c port/src/world/eagl_mvd.c port/src/render/eagl_irr.c port/src/core/eagl_bpd.c port/src/core/viv.c -lm
 *   parttest <level dir> [def name ...]       (the output equals `python3 tools/particle.py <level dir> ...`) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "particle/eagl_part.h"
#include "core/viv.h"

static uint32_t crc32_str(const char *s) {
    uint32_t c = 0xFFFFFFFFu;
    for (; *s; s++) { c ^= (uint8_t)*s; for (int k = 0; k < 8; k++) c = c >> 1 ^ (0xEDB88320u & -(c & 1)); }
    return ~c;
}
static uint32_t g_state;
static uint32_t rnd(void *ctx) { (void)ctx; g_state = g_state * 0x41c64e6du + 0x3039u; return g_state; }
static uint32_t fb(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }
static uint32_t g_h; static int g_n;
static void emit(void *ctx, const EaglPartBatch *b) {
    (void)ctx;
    for (int i = 0; i < b->n; i++) {
        const EaglPartQuad *q = &b->q[i];
        g_n++;
        for (int k = 0; k < 4; k++) for (int c = 0; c < 3; c++) g_h = g_h * 31 + fb(q->p[k][c]);
        g_h = g_h * 31 + q->argb;
        for (int k = 0; k < 4; k++) for (int c = 0; c < 2; c++) g_h = g_h * 31 + fb(q->uv[k][c]);
    }
}
static int cmpu(const void *a, const void *b) { uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b; return x < y ? -1 : x > y; }

int main(int argc, char **argv) {
    if (argc < 2) return 1;
    char path[1024]; snprintf(path, sizeof(path), "%s/level.viv", argv[1]);
    Viv v; if (viv_open(&v, path)) { fprintf(stderr, "no %s\n", path); return 1; }
    const VivEntry *e = viv_find(&v, "levelfile.lfc");
    uint8_t *lfc = e ? viv_read(&v, e) : NULL;
    if (!lfc) return 1;
    EaglParts *P0 = eagl_parts_init(lfc, e->size, rnd, NULL, NULL, NULL);
    /* the definitions' types, sorted (the lfc lists them in its own order) */
    uint32_t n = 0, *types = malloc(4096 * sizeof(uint32_t));
    if (argc > 2) for (int i = 2; i < argc; i++) types[n++] = crc32_str(argv[i]);
    else {
        uint32_t no = *(uint32_t *)(lfc + 8), tab = *(uint32_t *)(lfc + 12), pc = crc32_str("PARTICLE"), oh = crc32_str("ObjectType");
        for (uint32_t i = 0; i < no; i++) {
            const uint8_t *r = lfc + tab + 12 * i;
            if (*(uint32_t *)r != pc) continue;
            uint32_t na = *(uint32_t *)(r + 4), off = *(uint32_t *)(r + 8);
            for (uint32_t k = 0; k < na; k++) {
                uint32_t ro = *(uint32_t *)(lfc + off + 4 * k);
                if (*(uint32_t *)(lfc + ro) == oh) { uint32_t t = *(uint32_t *)(lfc + ro + 12); int dup = 0;
                    for (uint32_t j = 0; j < n; j++) if (types[j] == t) dup = 1;
                    if (!dup) types[n++] = t; }
            }
        }
        qsort(types, n, 4, cmpu);
    }
    const float M[16] = { 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 3, 4, 1.5f, 1 };
    const float tgt[3] = { 0.5f, -6.0f, 0.0f };
    EaglPartCam cam; memset(&cam, 0, sizeof(cam));
    cam.right[0] = 1; cam.fwd[1] = 1; cam.up[2] = 1; cam.pos[0] = 0.5f; cam.pos[1] = -6.0f; cam.pos[2] = 1.7f;
    cam.fog_on = 1; cam.fog_start = 20.0f; cam.fog_end = 60.0f;
    for (uint32_t i = 0; i < n; i++) {
        if (!eagl_parts_has_def(P0, types[i])) continue;
        g_state = 0x12345;
        EaglParts *P = eagl_parts_init(lfc, e->size, rnd, NULL, NULL, NULL);
        int h = eagl_parts_create(P, types[i], 0);
        eagl_parts_set_matrix(P, h, M);
        eagl_parts_orient(P, h, tgt);
        printf("def %08x %s rt %d\n", (unsigned)types[i], eagl_parts_texture(P, types[i]), eagl_parts_render_type(P, types[i]));
        for (int f = 0; f < 120; f++) {
            eagl_parts_update(P, 2.0f);
            eagl_parts_frame(P, &cam);
            g_h = 0; g_n = 0;
            eagl_parts_emit(P, 0, 0x22, emit, NULL);
            if (f % 10 == 9 || g_n) printf("  f%d n %d h %08x%s\n", f, g_n, (unsigned)g_h, eagl_parts_count(P) ? "" : " dead");
            if (!eagl_parts_count(P)) break;
        }
        eagl_parts_free(P);
    }
    return 0;
}
