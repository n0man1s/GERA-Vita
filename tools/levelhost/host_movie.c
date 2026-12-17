/* Level-cycle host harness: no movie decoder on the host (movie.c needs FFmpeg's VP6): every movie is missing. */
#include <stddef.h>
#include "movie/movie.h"
void movie_init(const char *data_root, void (*log)(const char *line)) { (void)data_root; (void)log; }
int  movie_find(const char *name, char *base, int cap) { (void)name; if (base && cap) base[0] = 0; return 0; }
void movie_set_subtitle_option(int on) { (void)on; }
int  movie_play(const char *name, int subtitles, MovieSkipFn skip, void *ctx, MovieStats *stats) { (void)name; (void)subtitles; (void)skip; (void)ctx; (void)stats; return 0; }
void movie_set_overlay(void (*fn)(void)) { (void)fn; }
MovieSession *movie_begin(const char *name, int subtitles, MovieStats *stats, int beside_load) { (void)name; (void)subtitles; (void)stats; (void)beside_load; return NULL; }
int  movie_step(MovieSession *m, MovieSkipFn skip, void *ctx) { (void)m; (void)skip; (void)ctx; return 0; }
int  movie_end(MovieSession *m) { (void)m; return 0; }
int  movie_pressed(int set) { (void)set; return 0; }
/* the newer movie entry points: nothing to do without a decoder */
void movie_watch_thread(const char *name) { (void)name; }
void movie_skip_now(MovieSession *m, int set) { (void)m; (void)set; }
void movie_load_done(MovieSession *m) { (void)m; }
