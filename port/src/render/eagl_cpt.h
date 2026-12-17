/* EAGL compartments: level geometry split across .cpt (header, textures, .data) and .rtc (ELF tail).
 * Original GERA code. */
#pragma once
#include <stdint.h>
#include "render/eagl_elf.h"

typedef struct {
    float *pos;              /* malloc'd float3, dequantised to world space */
    float *uv;               /* malloc'd float2 (/1024), or NULL for untextured meshes */
    float *uv2;              /* malloc'd float2 lightmap/second set, or NULL */
    uint8_t *rgba;           /* malloc'd vertex colours, RGBA */
    const uint32_t *normal;  /* packed 11:11:10, inside the object's data */
    const uint16_t *indices; /* triangle-strip indices, inside the object's data */
    uint32_t count, nindices;
    char texture[8];     /* first texture (base) */
    char textures[3][8]; /* all texture references in order: base, then lightmap / second base */
    uint32_t ntextures;
    uint8_t clamp[3]; /* per texture stage: bit 0 clamp U, bit 1 clamp V (TAR XBOXEXTOBJ_SetClampU/V) */
    /* per texture stage: TAR SetMIPMAPMode (MMM_OFF 0, MMM_NEAREST 1, MMM_LINEAR 2); a TAR
     * without it keeps the constructor's MMM_LINEAR */
    uint8_t mip[3];
    /* shader family: ParentRM_Moh3_Cpt_<family> ("Texture1Lightmap"), or
     * "Msh_<family>" for placed-object meshes (ParentRM_Moh3_Msh_<family>) */
    char family[32];
    /* Msh_Texture1Envmap: the position its program uses for the view vector (malloc'd float3) */
    float *envpos;
    float *uv3; /* malloc'd float2 third set (Texture2Lightmap's lightmap), or NULL */
    /* Shader parameters from the render method's parameter table:
     * ps = pixel-shader constants 0..3 (default 0,0,1,1); vs = family-specific vertex constants
     * (Texture1Envmap: vs[0].x = projection mode; Falloff: vs = clamp, offset/scale, colour facing, colour edge-on).
     * fog_c / fog_k: fog colour scale and strength from the family's constants. */
    float ps[4][4], vs[4][4];
    float fog_c, fog_k;
    /* GeoPrimState render state (parsed from the state string the method links to) */
    struct {
        /* const_alpha: factor uses the blend colour's alpha */
        uint8_t blend, atest, aref, zwrite, cull, const_alpha;
        uint16_t src, dst, eq; /* GL blend factors / equation */
        uint32_t colour;       /* XBOXEXTOBJ_SetBlendColour, ARGB */
    } st;
    /* placed-object meshes: the .msh header's +0x44 render flags (staticmesh keeps the header as the mesh
     * definition; read them): 1 refraction (bucket 0x12 after the screen copy),
     * 2 glow mask (bucket 0x15, alpha writes only), 4 stencil mark. 0 for compartment meshes. */
    uint8_t mshflags;
    /* the object (the compartment's model index: object table order) and render method k, which is its visibility group
     * (the __Model's group list +0xcc holds RM k as group k: checked on 1_3, 1_10, 1_30, 1_41), for the vis tree's
     * leaf records (variant 4 lights, eagl_light.h) */
    uint16_t obj, rmk;
    /* placed-object meshes: the .msh model slot (0 the definition's +0x20 model, the opaque buckets; 1 its
     * +0x24 model, the distance-sorted translucent bucket) */
    uint8_t slot;
    /* the texture matrices the family's vertex program applies (row-vector 4x4 in the object's data, uploaded as is by
     * the method's op 5/6 command: uv' = u row0 + v row1 + row3); [0] stage 0 (Msh_Texture1 / Texture1Envmap c[-76],
     * Msh_Texture2 c[-75]), [1] stage 1 (Msh_Texture2 c[-71]). NULL: identity. The MatAnim entries (eagl_obj.h) write
     * them in place. */
    const float *texm[2];
    /* Msh_Refractive_* (bucket 0x12): the screen offset's constants as the vertex programs use them (decoded
     * Moh3_Msh_Refractive_Texture13 / Texture1Lightmap3 / Falloff3): {k.x, k.y, k.z, strength}, the offset from the
     * screen uv u being (u + k.y) x k.z x strength x k.x x the clip w (Texture1: k = c[-72], strength c[-67].x;
     * Texture1Lightmap: c[-61], c[-56].x; Falloff: c[-68], c[-60].x). 0 for the other families. */
    float rfr[4];
} EaglCptMesh;

typedef struct {
    uint8_t *cpt; /* the .cpt file (owned): its SHPX texture pack is used in place */
    uint32_t cpt_size;
    const uint8_t *pack; /* SHPX texture pack inside cpt, or NULL */
    uint32_t pack_size;
    uint8_t **objdata; /* relocated .data of each object (owned) */
    uint32_t *objsize; /* their sizes (eagl_cpt_add_object's objects; 0 for a compartment's) */
    uint32_t nobj;
    /* per object: its __Model's +0x8c (the model's centre; the original keys a compartment's models 1.. in bucket 9 by
     * int(|centre - camera|^2)), (0, 0, 0) for an object without one */
    float (*ocentre)[3];
    EaglCptMesh *meshes;
    uint32_t nmesh;
    float bmin[3], bmax[3];
} EaglCpt;

/* Takes ownership of `cpt` (malloc'd). `rtc` is only read during the call. */
void eagl_cpt_init(EaglCpt *c); /* an empty container (for placed-object meshes) */
/* Opens one complete ELF object (read during the call only) and appends its meshes. 0 on success. */
int eagl_cpt_add_object(EaglCpt *c, const uint8_t *elf, uint32_t size);
/* Transforms meshes [first, c->nmesh) by a 4x4 row-vector matrix (positions and env positions; normals stay in
 * object space, as the placed-object env-map program uses them) and grows the bounds. */
void eagl_cpt_transform(EaglCpt *c, uint32_t first, const float M[16]);
int eagl_cpt_load(EaglCpt *c, uint8_t *cpt, uint32_t cpt_size, const uint8_t *rtc, uint32_t rtc_size);
void eagl_cpt_free(EaglCpt *c);

/* GeoPrimState string -> m->st (the engine's defaults for missing keys) */
void eagl_cpt_parse_state(EaglCptMesh *m, const char *s);
