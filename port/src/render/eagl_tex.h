/* Texture upload with the image's mip chain, and the TAR's mip mode per binding. Original GERA code. */
#pragma once
#include <vitaGL.h>
#include "render/eagl_shpx.h"

/* EAGL::MipMapMode (TAR SetMIPMAPMode; the parser stores it at +0x1c, the stage apply writes it as
 * D3DTSS_MIPFILTER): MMM_OFF 0 = D3DTEXF_NONE (top level only), MMM_NEAREST 1 = POINT, MMM_LINEAR 2 = LINEAR.
 * A TAR without SetMIPMAPMode keeps the constructor's default (+0x1c = 2), as characters, weapons and
 * particles do. */
enum { TEX_MIP_OFF = 0, TEX_MIP_NEAREST = 1, TEX_MIP_LINEAR = 2, TEX_MIP_DEFAULT = TEX_MIP_LINEAR };

/* Uploads every decoded level (bilinear, repeat, mip mode off). DXT levels go in as they are; RGBA levels are written
 * over the chain vitaGL allocates, since vitaGL builds uncompressed mips itself from the top level. */
GLuint tex_upload(const ShpxImage *img);
/* The same, with the minimum alpha already made by tex_upload_min_alpha (another thread may make it; -1: scanned
 * here). The levels tex_upload keeps (no GL), and that minimum alpha (0..255). */
GLuint tex_upload_pre(const ShpxImage *img, int amin);
int tex_upload_levels(const ShpxImage *img);
int tex_upload_min_alpha(const ShpxImage *img);
/* Deletes a texture made by tex_upload (its name may be reused by any texture). */
void tex_delete(GLuint t);
/* The smallest alpha (0..255) a texture made by tex_upload can return to a sample, over the levels uploaded (-1 for any
 * other texture). */
int tex_min_alpha(GLuint t);
/* Levels uploaded for a texture made by tex_upload (1 for any other). */
int tex_levels(GLuint t);
/* Sets the bound texture's minification for a TAR mip mode (only when it changes; textures without mips stay as
 * they are, which samples the same). Magnification stays bilinear: every campaign TAR is FM_BILINEAR. */
void tex_mip_mode(GLuint t, int mode);
/* (debug) nonzero: tex_mip_mode samples every texture as MMM_OFF (the debug Select cycle's "mip filtering" setting) */
extern int tex_mips_off;
/* Totals since start: uploads, uploads with a mip chain, bytes of the lower levels (the source sizes: DXT as stored,
 * RGBA at 4 bytes a texel). */
void tex_stats(unsigned *uploads, unsigned *chains, unsigned *chain_bytes);
