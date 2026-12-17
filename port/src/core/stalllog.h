#ifndef GERA_STALLLOG_H
#define GERA_STALLLOG_H
/* the stall / freeze log (GERA_STALL_LOG builds): a release-timing build whose only
 * card writes are ux0:data/GERA/stall.log (the previous run's kept as stall-prev.log). A watcher thread polls two
 * present counters every 10 ms:
 *  - a gap of >= 150 ms in the main thread's presents is a STALL line: where the main thread was (the WD() section and
 *    the modules' watchdog marks, its status and wait object), sampled every 10 ms once the gap passes 100 ms;
 *  - a gap of >= 3 s with nothing presented by any thread is a FREEZE report: every thread's state twice, a second
 *    apart (status, wait object by name, a mutex's owner, CPU time used in between), again at 10 s and 30 s, then
 *    (GERA_STALL_DUMP) a crash on purpose for the system's core dump of every thread;
 *  - a gap of the main thread's of >= 60 s while the loading screen or a movie presents: one LONG WAIT report.
 * The text is kept in memory and written at level starts, at a freeze, at exit and once 48 KB have piled up. The main
 * thread only bumps counters and stores pointers (WD), plus a memory line at each level start and every ~60 s. */
#include <stdint.h>
#ifdef GERA_STALL_LOG
extern volatile uint32_t gera_beat_main; /* the main thread presented (rq_vglSwapBuffers, the movie step) */
extern volatile uint32_t gera_beat_aux;  /* another thread presented (the loading screen, the movie presenter) */
#define STALL_BEAT_MAIN() (gera_beat_main++)
#define STALL_BEAT_AUX()  (gera_beat_aux++)
void stall_boot(void);                                                       /* main(), first: the files */
void stall_start(volatile const char *volatile *where, volatile int *frame); /* (main thread) after the start-up */
void stall_session(const char *level, int session); /* (main thread) a level's session starts */
void stall_mem(const char *when); /* (main thread) a memory line: newlib's heap, vitaGL's free memory */
void stall_exit(void);            /* (main thread) the app quits: what's left written */
#else
#define STALL_BEAT_MAIN() ((void)0)
#define STALL_BEAT_AUX()  ((void)0)
#endif
#endif
