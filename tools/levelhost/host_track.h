/* Level-cycle host harness (tools/levelhost): the bookkeeping GERA's host build reports through. */
#ifndef HOST_TRACK_H
#define HOST_TRACK_H
extern int host_session;                       /* the level session the allocations are stamped with (0: start-up) */
void host_problem(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void host_site_print(const char *fmt, int a, int b, void *site);
void host_vblank(int n);
void host_exit(int res);
int host_gl_report(int sess, int verbose);
int host_vgl_report(int sess);
int host_kobj_report(int sess);
int host_site_kept(void *site);               /* keep.txt's "@function" rules */
/* GERA's calls (main.c, GERA_HOST builds) */
void host_startup_done(void);                  /* one-time start-up finished: the statics' reference snapshot */
void host_level_begin(const char *level);      /* a level session starts (its allocations get a new stamp) */
void host_level_end(const char *level, int sess);   /* session sess's teardown is done: what it left behind is reported */
int host_frames(void);                         /* HOST_FRAMES: the frames each level runs before it ends */
#endif
