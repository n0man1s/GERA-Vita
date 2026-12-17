/* Host survey: does every compartment group's geometry lie inside the box of the visibility-tree leaf
 * that names it (each group is named by exactly one leaf record, all models)? Prints, per level, the groups whose
 * vertices fall outside their leaf's OBB (+0xc half extents, +0x18 axes, +0x3c centre) by more than 1 cm, and the
 * worst excess.
 *   cc -O1 -no-pie -Iport/src -o build/cptleafbox tools/cptleafbox.c port/src/render/eagl_cpt.c port/src/render/eagl_elf.c port/src/render/eagl_model.c port/src/core/viv.c -lm
 *   build/cptleafbox "GoldenEye Rogue Agent/DATA/1" 1_3 ... */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <malloc.h>
#include "core/viv.h"
#include "render/eagl_cpt.h"
static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static float rdf(const uint8_t *p) { float v; memcpy(&v, p, 4); return v; }
int main(int argc, char **argv) {
    mallopt(M_MMAP_THRESHOLD, 1 << 30);
    for (int a = 2; a < argc; a++) {
        char p[512]; snprintf(p, sizeof p, "%s/%s/comp.viv", argv[1], argv[a]);
        Viv v; if (viv_open(&v, p)) continue;
        int nout = 0, ngrp = 0, nomiss = 0; float worst = 0; char wn[96] = "";
        for (int c = 0; c < 64; c++) {
            char n[64]; snprintf(n, sizeof n, "%s_Art_c%d.cpt", argv[a], c);
            const VivEntry *ec = viv_find(&v, n); if (!ec) continue;
            n[strlen(n) - 3] = 0; strcat(n, "rtc");
            const VivEntry *er = viv_find(&v, n); if (!er) continue;
            uint8_t *cpt = viv_read(&v, ec), *rtc = viv_read(&v, er);
            EaglCpt C; if (eagl_cpt_load(&C, cpt, ec->size, rtc, er->size)) { free(rtc); continue; }
            const uint8_t *cb = C.cpt;
            uint32_t st[256], ns = 0; st[ns++] = rd32(cb + 0x4c);
            uint8_t *seen = calloc(C.nmesh + 1, 1);
            while (ns) {
                uint32_t x = st[--ns]; if (!x) continue;
                const uint8_t *nd = cb + x;
                if (rd32(nd + 4) != 1) { if (ns < 254) { st[ns++] = rd32(nd + 0x48); st[ns++] = rd32(nd + 0x4c); } continue; }
                uint32_t L = rd32(nd + 0x48); if (!L) continue;
                uint32_t nm = rd32(cb + L);
                for (uint32_t mo = 0; mo < nm; mo++) {
                    uint32_t q = rd32(cb + L + 4 + 4 * mo); if (!q) continue;
                    uint32_t nr = rd32(cb + q);
                    for (uint32_t r = 0; r < nr; r++) {
                        uint32_t g = rd32(cb + q + 4 + 20 * r);
                        for (uint32_t m = 0; m < C.nmesh; m++) {
                            const EaglCptMesh *me = &C.meshes[m];
                            if (me->obj != mo || me->rmk != g) continue;
                            seen[m] = 1; ngrp++;
                            float ex = 0;
                            for (uint32_t i = 0; i < me->count; i++) {
                                float d[3] = { me->pos[3 * i] - rdf(nd + 0x3c), me->pos[3 * i + 1] - rdf(nd + 0x40), me->pos[3 * i + 2] - rdf(nd + 0x44) };
                                for (int k = 0; k < 3; k++) {
                                    const uint8_t *ax = nd + 0x18 + 12 * k;
                                    float t = fabsf(d[0] * rdf(ax) + d[1] * rdf(ax + 4) + d[2] * rdf(ax + 8)) - rdf(nd + 0xc + 4 * k);
                                    if (t > ex) ex = t;
                                }
                            }
                            if (ex > 0.01f) nout++;
                            if (ex > worst) { worst = ex; snprintf(wn, sizeof wn, "c%d m%u (%s)", c, m, me->family); }
                        }
                    }
                }
            }
            for (uint32_t m = 0; m < C.nmesh; m++) if (!seen[m]) nomiss++;
            free(seen); eagl_cpt_free(&C); free(rtc);
        }
        printf("%s: %d groups, %d outside their leaf box by > 1 cm (worst %.3f m, %s); %d meshes named by no leaf\n",
               argv[a], ngrp, nout, worst, wn, nomiss);
    }
    return 0;
}
