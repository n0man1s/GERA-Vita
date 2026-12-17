/* GERA: the GPU profiler (GERA_GPUPROF builds, with GERA_PROF). Original GERA code, no game behaviour.
 *
 * The GPU's own time per scene, from vitaGL's fragment notification: every sceGxmEndScene (vitaGL's scene_reset at a
 * render-target change, and vglSwapBuffers) passes query_fence, whose value it raises by one per scene and which the
 * GPU writes when that scene's fragment work is done. The link wraps sceGxmEndScene (-Wl,--wrap), so each scene is
 * logged with its CPU submit time and the profiler section it ended in; a polling thread (core 3 when CapUnlocker
 * opens it, else any core) stamps the time each one completes. A scene's GPU time is its completion minus the later of
 * its submit and the previous scene's completion (fragment work starts at EndScene; vertex work that ran earlier,
 * alongside the CPU's recording, is not counted). The CPU's waits inside sceGxmBeginScene /
 * sceGxmDisplayQueueAddEntry and the draw calls (count and indices by section) are wrapped too. */
#pragma once
#include <stdint.h>
#include <stdio.h>

#ifdef GERA_GPUPROF
void gp_init(void);                        /* the polling thread */
void gp_section(const char *label);        /* the profiler's current section (prof_mark) */
void gp_tag_next_scene(const char *label); /* the next scene to end gets this label (the split's tiny target) */
void gp_report(FILE *f, int nframes, double window_us);
/* per frame: gp_frame(f) at each frame's start tags the scenes ended from then on; gp_frame_gpu(f) gives
 * frame f's GPU time (its scenes' busy time), scene count and a "label ms; ..." list once all its scenes are done
 * (returns 0 while some are pending). gp_frame_cpu: this frame's shader-patcher program creations and texture uploads
 * (count, us), read and cleared. */
void gp_frame(int frame);
int gp_frame_gpu(int frame, uint32_t *busy_us, int *nscenes, char *desc, int desc_len);
void gp_frame_cpu(uint32_t *nprog, uint32_t *prog_us, uint32_t *ntex, uint32_t *tex_us);
#else
#define gp_init()            ((void)0)
#define gp_section(l)        ((void)0)
#define gp_tag_next_scene(l) ((void)0)
#define gp_report(f, n, w)   ((void)0)
#define gp_frame(f)          ((void)0)
#endif
