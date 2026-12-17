/* Level-cycle host harness: what a level session leaves behind after its teardown.
 * - The heap: GERA's malloc / calloc / realloc / free / strdup are wrapped (-Wl,--wrap) and every live block is stamped
 *   with the session that made it and its call site (3 frames). After a level's teardown every block of that session
 *   still live is listed by site.
 * - The statics: every writable object of GERA's own sources (file-scope and function-scope, from the binary's symbol
 *   table) is copied when the start-up is done; after a teardown each one that differs is listed, unless keep.txt says
 *   it is kept across levels on purpose (as the original's SCoreGameSettings, the profile, the start-up's state).
 * - GL objects, vglAlloc blocks and kernel objects (host_gl.c, host_sce.c) of the session.
 * Results go to stdout; HOST_STRICT=1 makes any finding fail the run (exit 3). */
#define _GNU_SOURCE
#include <elf.h>
#include <link.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "host_track.h"

int host_session;
static int n_problems, n_findings;
void host_problem(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    printf("[host] PROBLEM: "); vprintf(fmt, ap); printf("\n"); fflush(stdout);
    va_end(ap); n_problems++;
}

/* ---- symbolization (addr2line on the binary; non-PIE build) */
static char exe[512];
/* (the addresses are printed as @0x...: tools/levelhost/sym.py turns them into functions and lines afterwards) */
static void sym(void *a, char *out, int cap) { snprintf(out, (size_t)cap, "@%p", a); }
void host_site_print(const char *fmt, int a, int b, void *site) {
    char s[440]; sym(site, s, sizeof s);
    printf(fmt, a, b); printf(" %s\n", s);
}

static const char *site_keep(void *site);
/* ---- the heap */
typedef struct { uintptr_t p; uint32_t size; uint16_t sess, used; void *site[3]; } Blk;
#define HB (1u << 22)
static Blk *hb;
static pthread_mutex_t hm = PTHREAD_MUTEX_INITIALIZER;
static int track_on;
void *__real_malloc(size_t); void *__real_calloc(size_t, size_t); void *__real_realloc(void *, size_t); void __real_free(void *);
char *__real_strdup(const char *);
static uint32_t hh(uintptr_t p) { return (uint32_t)((p >> 3) * 2654435761u) & (HB - 1); }
static void h_add(void *p, size_t n, void *s0, void *s1, void *s2) {
    if (!p || !hb) return;
    pthread_mutex_lock(&hm);
    uint32_t i = hh((uintptr_t)p);
    while (hb[i].used == 1) i = (i + 1) & (HB - 1);
    hb[i].p = (uintptr_t)p; hb[i].size = (uint32_t)n; hb[i].sess = (uint16_t)host_session; hb[i].used = 1;
    hb[i].site[0] = s0; hb[i].site[1] = s1; hb[i].site[2] = s2;
    pthread_mutex_unlock(&hm);
}
static void h_del(void *p) {
    if (!p || !hb) return;
    pthread_mutex_lock(&hm);
    uint32_t i = hh((uintptr_t)p);
    for (uint32_t k = 0; k < HB && hb[i].used; k++, i = (i + 1) & (HB - 1))
        if (hb[i].used == 1 && hb[i].p == (uintptr_t)p) { hb[i].used = 2; break; }   /* (2: a tombstone) */
    pthread_mutex_unlock(&hm);
}
#define S0 __builtin_return_address(0)
#define S1 (__builtin_frame_address(1) ? __builtin_return_address(1) : NULL)
#define S2 (__builtin_frame_address(2) ? __builtin_return_address(2) : NULL)
void *__wrap_malloc(size_t n) { void *p = __real_malloc(n); h_add(p, n, S0, S1, S2); return p; }
void *__wrap_calloc(size_t a, size_t b) { void *p = __real_calloc(a, b); h_add(p, a * b, S0, S1, S2); return p; }
void *__wrap_realloc(void *o, size_t n) { void *p = __real_realloc(o, n); if (p) { h_del(o); h_add(p, n, S0, S1, S2); } return p; }
void __wrap_free(void *p) { h_del(p); __real_free(p); }
char *__wrap_strdup(const char *s) { char *p = __real_strdup(s); h_add(p, strlen(s) + 1, S0, S1, S2); return p; }

typedef struct { void *site[3]; int n; uint64_t bytes; } Grp;
static int grp_cmp(const void *a, const void *b) { const Grp *x = a, *y = b; return x->bytes < y->bytes ? 1 : x->bytes > y->bytes ? -1 : 0; }
static int kept_blocks;
static int heap_report(int sess, uint64_t *total) {
    static Grp g[4096]; int ng = 0; *total = 0; int nb = 0; kept_blocks = 0;
    pthread_mutex_lock(&hm);
    for (uint32_t i = 0; i < HB; i++) {
        Blk *b = &hb[i];
        if (b->used != 1 || b->sess != sess) continue;
        if (site_keep(b->site[0])) { kept_blocks++; continue; }
        nb++; *total += b->size;
        int k; for (k = 0; k < ng; k++) if (!memcmp(g[k].site, b->site, sizeof b->site)) break;
        if (k == ng) { if (ng == 4096) continue; memcpy(g[ng].site, b->site, sizeof b->site); g[ng].n = 0; g[ng].bytes = 0; ng++; }
        g[k].n++; g[k].bytes += b->size;
    }
    pthread_mutex_unlock(&hm);
    qsort(g, (size_t)ng, sizeof g[0], grp_cmp);
    for (int k = 0; k < ng && k < 60; k++) {
        char s0[440], s1[440], s2[440]; sym(g[k].site[0], s0, sizeof s0); sym(g[k].site[1], s1, sizeof s1); sym(g[k].site[2], s2, sizeof s2);
        printf("  heap: %d blocks, %llu bytes from %s <- %s <- %s\n", g[k].n, (unsigned long long)g[k].bytes, s0, s1, s2);
    }
    if (ng > 60) printf("  heap: ... %d more call sites\n", ng - 60);
    return nb;
}

/* ---- the functions (the call sites' names, for keep.txt's "@function" rules) */
typedef struct { uintptr_t a; uint32_t n; const char *name; } Fn;
static Fn *fns; static int nfns;
static int fn_cmp(const void *x, const void *y) { const Fn *a = x, *b = y; return a->a < b->a ? -1 : a->a > b->a; }
static const char *fn_of(void *addr) {
    uintptr_t a = (uintptr_t)addr; int lo = 0, hi = nfns - 1;
    while (lo <= hi) { int m = (lo + hi) / 2; if (fns[m].a > a) hi = m - 1; else if (fns[m].a + fns[m].n <= a) lo = m + 1; else return fns[m].name; }
    return "";
}
static char *keeptxt;
static const char *site_keep(void *site) {             /* keep.txt: "@function reason" */
    if (!keeptxt) return NULL;
    char key[200]; snprintf(key, sizeof key, "\n@%s ", fn_of(site));
    char *p = strstr(keeptxt, key);
    return p ? p + strlen(key) : NULL;
}
int host_site_kept(void *site) { return site_keep(site) != NULL; }

/* ---- the statics */
typedef struct { const char *file, *name; uint8_t *addr; uint32_t size; uint8_t *ref; const char *keep; } Var;
static Var *vars; static int nvars;
static const char *keep_reason(const char *file, const char *name) {
    if (!keeptxt) return NULL;
    char key[300]; snprintf(key, sizeof key, "\n%s:%s ", file, name);
    char *p = strstr(keeptxt, key);
    if (!p && strchr(name, '.')) {                       /* a function's static (name.N): "file:name." */
        snprintf(key, sizeof key, "\n%s:%.*s. ", file, (int)(strchr(name, '.') - name), name); p = strstr(keeptxt, key);
    }
    if (!p) { snprintf(key, sizeof key, "\n%s:* ", file); p = strstr(keeptxt, key); }
    if (!p) return NULL;
    p += strlen(key);
    return p;
}
static int ours(const char *f) {
    static const char *pre[] = { "eagl_", "snd", "main.c", "player.c", "viv.c", "ldscreen.c", "framepace.c", "dbgmenu.c", "movie_data.c", NULL };
    for (int i = 0; pre[i]; i++) if (!strncmp(f, pre[i], strlen(pre[i]))) return 1;
    return 0;
}
static void statics_load(void) {
    FILE *f = fopen(exe, "rb"); if (!f) { host_problem("cannot open %s", exe); return; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    uint8_t *d = __real_malloc((size_t)n);
    if (fread(d, 1, (size_t)n, f) != (size_t)n) { fclose(f); return; }
    fclose(f);
    Elf32_Ehdr *eh = (Elf32_Ehdr *)d; Elf32_Shdr *sh = (Elf32_Shdr *)(d + eh->e_shoff);
    /* the global objects GERA's sources define (host_globals.txt, from nm on its objects) */
    char *glob = NULL; const char *gp = getenv("HOST_GLOBALS");
    if (gp && (f = fopen(gp, "rb"))) { fseek(f, 0, SEEK_END); long m = ftell(f); fseek(f, 0, SEEK_SET); glob = __real_calloc(1, (size_t)m + 2); glob[0] = '\n'; if (fread(glob + 1, 1, (size_t)m, f)) {} fclose(f); }
    vars = __real_calloc(200000, sizeof *vars);
    for (int s = 0; s < eh->e_shnum; s++) {
        if (sh[s].sh_type != SHT_SYMTAB) continue;
        Elf32_Sym *sy = (Elf32_Sym *)(d + sh[s].sh_offset); int ns = (int)(sh[s].sh_size / sizeof *sy);
        const char *str = (const char *)(d + sh[sh[s].sh_link].sh_offset);
        const char *file = "";
        for (int i = 0; i < ns; i++) {
            int t = ELF32_ST_TYPE(sy[i].st_info), b = ELF32_ST_BIND(sy[i].st_info);
            if (t == STT_FILE) { file = str + sy[i].st_name; continue; }
            if (t == STT_FUNC && sy[i].st_size) {
                if (!fns) fns = __real_calloc(200000, sizeof *fns);
                if (nfns < 200000) { fns[nfns].a = sy[i].st_value; fns[nfns].n = sy[i].st_size; fns[nfns].name = str + sy[i].st_name; nfns++; }
                continue;
            }
            if (t != STT_OBJECT || !sy[i].st_size || sy[i].st_shndx == 0 || sy[i].st_shndx >= eh->e_shnum) continue;
            Elf32_Shdr *ss = &sh[sy[i].st_shndx];
            if (!(ss->sh_flags & SHF_WRITE)) continue;
            const char *nm = str + sy[i].st_name, *fl = file;
            if (b == STB_LOCAL) { if (!ours(file)) continue; }
            else {
                char key[260]; snprintf(key, sizeof key, "\n%s ", nm);
                char *p = glob ? strstr(glob, key) : NULL;
                if (!p) continue;
                p += strlen(key); static char fbuf[200000]; static int fo;
                int l = (int)strcspn(p, "\n"); if (fo + l + 1 > (int)sizeof fbuf) continue;
                memcpy(fbuf + fo, p, (size_t)l); fbuf[fo + l] = 0; fl = fbuf + fo; fo += l + 1;
            }
            if (nvars == 200000) break;
            Var *v = &vars[nvars++]; v->file = fl; v->name = nm; v->addr = (uint8_t *)(uintptr_t)sy[i].st_value; v->size = sy[i].st_size;
        }
    }
    const char *kp = getenv("HOST_KEEP");
    if (kp && (f = fopen(kp, "rb"))) { fseek(f, 0, SEEK_END); long m = ftell(f); fseek(f, 0, SEEK_SET); keeptxt = __real_calloc(1, (size_t)m + 2); keeptxt[0] = '\n'; if (fread(keeptxt + 1, 1, (size_t)m, f)) {} fclose(f); }
    qsort(fns, (size_t)nfns, sizeof *fns, fn_cmp);
    uint64_t tot = 0;
    for (int i = 0; i < nvars; i++) { vars[i].keep = keep_reason(vars[i].file, vars[i].name); tot += vars[i].size; }
    printf("[host] %d writable statics of GERA's sources (%llu bytes)\n", nvars, (unsigned long long)tot);
}
static void statics_snapshot(void) {
    for (int i = 0; i < nvars; i++) { if (!vars[i].ref) vars[i].ref = __real_malloc(vars[i].size); memcpy(vars[i].ref, vars[i].addr, vars[i].size); }
}
static int statics_report(int verbose) {
    int bad = 0, kept = 0;
    for (int i = 0; i < nvars; i++) {
        Var *v = &vars[i];
        if (!memcmp(v->ref, v->addr, v->size)) continue;
        if (v->keep) { kept++; if (verbose) printf("  static kept: %s:%s (%s)\n", v->file, v->name, v->keep); continue; }
        int nd = 0, first = -1; for (uint32_t k = 0; k < v->size; k++) if (v->ref[k] != v->addr[k]) { nd++; if (first < 0) first = (int)k; }
        uint32_t a = 0, b = 0; if (first >= 0) { memcpy(&a, v->ref + (first & ~3), first + 4 <= (int)v->size ? 4 : 1); memcpy(&b, v->addr + (first & ~3), first + 4 <= (int)v->size ? 4 : 1); }
        printf("  static changed: %s:%s (%u bytes, %d differ from +0x%x: 0x%08x -> 0x%08x)\n", v->file, v->name, v->size, nd, first & ~3, a, b);
        bad++;
    }
    printf("  statics: %d changed, %d kept on purpose\n", bad, kept);
    return bad;
}

static int startup_done;
static char cur_level[64];
static void exe_path(void) { ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1); exe[n > 0 ? n : 0] = 0; }
__attribute__((constructor)) static void host_track_init(void) {
    exe_path();
    hb = mmap(NULL, (size_t)HB * sizeof(Blk), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (hb == MAP_FAILED) hb = NULL;
    setvbuf(stdout, NULL, _IOLBF, 0);
}
void host_startup_done(void) {
    if (startup_done) return;
    startup_done = 1; track_on = 1;
    statics_load(); statics_snapshot();
    printf("[host] start-up done: the reference snapshot taken\n");
}
void host_level_begin(const char *level) {
    host_session++;
    snprintf(cur_level, sizeof cur_level, "%s", level);
    printf("[host] === session %d: %s\n", host_session, level);
}
void host_level_end(const char *level, int sess) {
    int verbose = getenv("HOST_VERBOSE") != NULL;
    printf("[host] --- session %d (%s) torn down: what it left behind\n", sess, level);
    uint64_t bytes; int nb = heap_report(sess, &bytes);
    printf("  heap: %d blocks (%llu bytes) of the session still live (%d kept on purpose)\n", nb, (unsigned long long)bytes, kept_blocks);
    int ng = host_gl_report(sess, 1), nv = host_vgl_report(sess), nk = host_kobj_report(sess);
    int ns = statics_report(verbose);
    int f = (nb > 0) + (ng > 0) + (nv > 0) + (nk > 0) + (ns > 0);
    n_findings += f;
    printf("[host] session %d (%s): %s\n", sess, level, f ? "LEFT STATE BEHIND" : "clean");
    fflush(stdout);
}
int host_frames(void) { const char *e = getenv("HOST_FRAMES"); return e ? atoi(e) : 300; }
void host_exit(int res) {
    printf("[host] exit %d: %d problems, %d findings\n", res, n_problems, n_findings);
    fflush(stdout);
    if (getenv("HOST_STRICT") && (n_problems || n_findings)) _exit(3);
}
