/* AI navigation mesh: <level>_P_AStar.bpd, the second PROPERTYDATA file.
 * Convex areas over a vertex table, with edge neighbours; one BSP per zone gives the area of a point.
 * Original GERA code. */
#pragma once
#include <stdint.h>

typedef struct {
    uint8_t nv, nn;     /* +4 edges without / with a neighbour (the polygon has nv + nn vertices) */
    uint8_t b6, zone;   /* +6 (always 1), +7 zone id */
    const uint16_t *vi; /* +8 vertex indices */
    const uint8_t *nb;  /* +0xc neighbours {u16 area & 0x3fff (high bits: flags), u8 edge v0, u8 edge v1} */
} EaglNavArea;

typedef struct EaglNav {
    /* the file (owned) */
    uint8_t *d;
    uint32_t size;
    /* vec3 */
    const float *v;
    int nverts;
    EaglNavArea *a;
    int nareas;
    struct {
        const uint8_t *bsp;
        uint32_t nodes;
        uint8_t id;
    } *z;
    int nzones;
} EaglNav;

int eagl_nav_load(EaglNav *n, uint8_t *file, uint32_t size); /* takes the buffer; 0 ok */
void eagl_nav_free(EaglNav *n);
int eagl_nav_bsp(const EaglNav *n, unsigned zone, const float p[3]);          /* area or -1 */
int eagl_nav_inside(const EaglNav *n, int area, const float p[3], float *dz); /* 1 inside (2D) */
int eagl_nav_neighbour(const EaglNav *n, int area, int k, int *e0, int *e1);  /* area index of neighbour k */
