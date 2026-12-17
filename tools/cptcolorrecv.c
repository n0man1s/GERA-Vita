/* Host survey: which compartment Color-family groups are shadow receivers in the original's sense: a leaf
 * record (model 0, the only receiving model) naming the group with flags bit 0 (then enables it with variant 5).
 *   cc -O1 -no-pie -Iport/src -o build/cptcolorrecv tools/cptcolorrecv.c port/src/render/eagl_cpt.c port/src/render/eagl_shadow.c port/src/render/eagl_elf.c port/src/render/eagl_model.c port/src/core/eagl_bpd.c port/src/core/viv.c -lm
 *   build/cptcolorrecv "GoldenEye Rogue Agent/DATA/1" 1_3 ... */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include "core/viv.h"
#include "render/eagl_cpt.h"
#include "render/eagl_shadow.h"
static int box(void *ctx, int model, int group, float mn[3], float mx[3]) {
    (void)ctx; (void)model; (void)group; for (int a = 0; a < 3; a++) { mn[a] = -1e6f; mx[a] = 1e6f; } return 1;
}
int main(int argc, char **argv) {
    mallopt(M_MMAP_THRESHOLD, 1 << 30);
    int ncol = 0, nrecv = 0, nrecall = 0, nall = 0;
    for (int a = 2; a < argc; a++) {
        char p[512]; snprintf(p, sizeof p, "%s/%s/comp.viv", argv[1], argv[a]);
        Viv v; if (viv_open(&v, p)) continue;
        for (int c = 0; c < 64; c++) {
            char n[64]; snprintf(n, sizeof n, "%s_Art_c%d.cpt", argv[a], c);
            const VivEntry *ec = viv_find(&v, n); if (!ec) continue;
            n[strlen(n) - 3] = 0; strcat(n, "rtc");
            const VivEntry *er = viv_find(&v, n); if (!er) continue;
            uint8_t *cpt = viv_read(&v, ec), *rtc = viv_read(&v, er);
            EaglCpt C; if (eagl_cpt_load(&C, cpt, ec->size, rtc, er->size)) { free(rtc); continue; }
            EaglShadowCpt T;
            if (eagl_shadow_cpt_init(&T, C.cpt, C.cpt_size, box, NULL)) { printf("%s c%d: no tree\n", argv[a], c); eagl_cpt_free(&C); free(rtc); continue; }
            int ng = 0;
            for (uint32_t m = 0; m < C.nmesh; m++) if (!C.meshes[m].obj && C.meshes[m].rmk + 1 > ng) ng = C.meshes[m].rmk + 1;
            uint8_t *any = calloc(ng + 1, 1), *on = calloc(ng + 1, 1);
            for (uint32_t li = 0; li < T.nleaf; li++) {
                for (uint32_t i = 0; i < T.nnode; i++) T.flags[i] = 0;
                T.flags[T.leaves[li]] = 0x800 | 0x2000;
                eagl_shadow_cpt_groups(&T, 0x2000, 0, on, ng);
                for (int g = 0; g < ng; g++) any[g] |= on[g];
            }
            for (uint32_t m = 0; m < C.nmesh; m++) {
                const EaglCptMesh *me = &C.meshes[m];
                if (me->obj) continue;
                nall++; nrecall += any[me->rmk];
                if (strcmp(me->family, "Color")) continue;
                ncol++; nrecv += any[me->rmk];
                printf("%s c%d m%u grp %u: Color, receiver %d\n", argv[a], c, m, me->rmk, any[me->rmk]);
            }
            free(any); free(on); eagl_shadow_cpt_free(&T); eagl_cpt_free(&C); free(rtc);
        }
    }
    printf("== model-0 meshes %d (receivers %d); Color %d (receivers %d)\n", nall, nrecall, ncol, nrecv);
    return 0;
}
