/* Pre-rendered movie playback: the shell's CMoviePlayer, traced from the Xbox
 * executable. Original GERA code.
 *
 * The original plays a movie in a loop of its own that blocks the game: it draws each frame (scaled to
 * fit the screen with the aspect ratio kept, centred: min(screen w / movie w, screen h / movie h)),
 * the subtitles of the frame, calls the caller's per-frame callback (+0xa0) and its skip poll (+0x9c, which returns
 * 0 to stop the movie), and stops after the last frame. The VP6 frames go through FFmpeg's decoder (the Xbox has
 * EA's own build of On2's: VP6_CODEC_INTERNAL), converted with the Xbox player's full-range BT.601 factors (the
 * table: R = Y + 1.402 (V - 128), G = Y - 0.3441 (U - 128) - 0.7141 (V - 128), B = Y + 1.772 (U - 128)).
 * The soundtrack (the file's SCHl stream, EALayer3) plays through snd.c and is the clock the frames follow.
 * GERA: decoding runs on a thread ahead of the display (a queue of frames); GERA sets no clock speeds
 * (the player's plugins do). The frames are drawn in software and presented by a thread of their own (movie.c, "the
 * presenter thread"), so the main thread's work cannot hold the picture back. */
#pragma once

/* the caller's skip poll (+0x9c): 0 stops the movie, 1 lets it play on. Called once per displayed loop. */
typedef int (*MovieSkipFn)(void *ctx);

typedef struct {
    int frames_shown, frames_decoded, frames_total;
    float decode_ms_mean, decode_ms_max; /* per frame, on the decode thread */
    int late;                            /* decoded frames passed over: a later one was already due */
    int skipped;                         /* stopped by the skip poll */
    float seconds;
} MovieStats;

/* data_root: "ux0:data/GERA/" (the movies are DATA/SHARED/MOVIES/<name>.vp6, the font DATA/LANGFONT.xfn) */
void movie_init(const char *data_root, void (*log)(const char *line));
/* the movie's base name from a trigger / config / FSCommand name, and whether its .vp6
 * exists (the language sub-folders of a multi-language SKU are not used by the US game) */
int movie_find(const char *name, char *base, int cap);
/* the profile's subtitle option (profile +0x40 bit 0; GERA has no profile yet: on) */
void movie_set_subtitle_option(int on);
/* plays the movie to its end or until skip returns 0. subtitles: 0 per the profile's option (every caller
 * of the game), 1 on, 2 off. Blocking; draws and presents its own frames; the caller holds the
 * game's sound (here snd_pause_all) as the original's callers do. Returns 1 if it played. */
int movie_play(const char *name, int subtitles, MovieSkipFn skip, void *ctx, MovieStats *stats);
/* the same loop in steps, for a movie played while the caller works (a level's intro_movie with movie_load:
 * steps the loader every movie frame). movie_begin opens it (NULL if it cannot play); beside_load puts the
 * decoder on core 1 (the caller keeps core 0 busy). movie_step is one pass of the player loop (the due frame, the
 * subtitles, the present, the skip poll): 1 while it plays on. movie_end closes it; 1 if it played. Between steps
 * the caller's GL state is its own: a step leaves depth test, culling, stencil and blending off, program 0, no
 * buffers bound and texture unit 0 active. */
/* GERA: a drawing the host puts over every movie frame, just before it is presented (the debug menu's memory overlay);
 * NULL none. Only on the GL path (no presenter): the presenter thread draws without GL. It is called with the
 * full-screen viewport and may change GL state: the player sets its own each frame. */
void movie_set_overlay(void (*fn)(void));
/* GERA: (measurement) a thread whose CPU time the movie log reports (the sound mixer, feeder, compartment reader):
 * called by the thread itself; again by name replaces the id */
void movie_watch_thread(const char *name);
int movie_watch_uid(const char *name); /* (measurement) its thread id, 0 none */
typedef struct MovieSession MovieSession;
MovieSession *movie_begin(const char *name, int subtitles, MovieStats *stats, int beside_load);
int movie_step(MovieSession *m, MovieSkipFn skip, void *ctx);
int movie_end(MovieSession *m);

/* the skip polls' buttons, by the Xbox positions (the menu actions of: 0x82 A = cross, 0x8a Back = select,
 * ...): a press since the previous poll */
enum {
    MOVIE_SKIP_GAME = 1, /* actions 0x82, 0x8a (cross, select) */
    /* 0x82, 0x83, 0x85..0x91 (everything but circle: cross, square, the
     * shoulders, start, select, the D-pad, triangle) */
    MOVIE_SKIP_SHELL = 2
};
int movie_pressed(int set);
/* GERA: the level's load beside the movie is over (intro_finish): movie_step paces itself on the v-blank
 * again, as for a movie played on its own (beside the load the loader's ticks pace it; without this the main thread
 * spun through movie_step for the rest of the intro) */
void movie_load_done(MovieSession *m);
/* GERA: a press of the set while the presenter thread draws stops the picture (black) and mutes the soundtrack at
 * once; the movie ends at the caller's next movie_step, as a skip. Only for a movie no caller keeps playing after
 * a press (the level intro beside the load; not the warp movie, which waits for its streaming). */
void movie_skip_now(MovieSession *m, int set);
