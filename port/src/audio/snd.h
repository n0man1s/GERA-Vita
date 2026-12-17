/* GERA audio runtime: the game's sound layer and the alias / bus layer
 * (..0x21d5xx) on top of the decoders (snd_codec.h), streams (snd_stream.h) and the music
 * (snd_path.h). The mixer runs in its own thread on the Vita (sceAudioOut, 48 kHz stereo). */
#ifndef SND_H
#define SND_H
#include <stdint.h>

typedef uint32_t (*SndRandFn)(void *ctx); /* the game's generator (shared with the script) */

int snd_init(void);
void snd_shutdown(void);
void snd_set_rand(SndRandFn fn, void *ctx);

/* Level start: dir = the level's SOUND directory with a trailing '/'.
 * Loads audio.ubr, audio.bus, Str.ast's index, Scr.abk, the level bank (L<bank>.abk, 1 at a new level),
 * the music map and segment file; then the music starts. */
int snd_level_load(const char *dir, int bank);
void snd_level_free(void);
void snd_level_unload(void); /* the level's teardown: snd_level_free and the level's state as at the start-up */
/* the level restart: voices, music, ambient, speech, mixes */
void snd_restart(void);
void snd_ckpt_get(int *bank, uint32_t *amb, float *amb_vol, int *music); /* the checkpoint's sound fields */
void snd_bank_load(int bank); /* the level load / restart: the level bank read at once */
/* AsyncBankLoadTrigger: read on a thread, installed by snd_update */
void snd_bank_load_async(int bank);

/* Alias playback. pos: world position (NULL: 2D / at the listener). Returns a handle, 0 = nothing
 * played (unknown alias, chance roll, bank not loaded). */
uint32_t snd_play(uint32_t alias, const float *pos);
int snd_alias_loops(uint32_t alias); /* a chosen record of the alias is a looping one */
/* the level's audio.ubr has the alias */
int snd_has_alias(uint32_t alias);
/* playback: the first of the n aliases whose records are chosen (chance roll, loaded bank), their volume x
 * vol and pitch x pitch (each only when not 1), started at pos (NULL: 2D). Returns the handle, 0 nothing played. */
uint32_t snd_play_scaled(const uint32_t *alias, int n, const float *pos, float vol, float pitch);
/* for request: the first of the n aliases with chosen records, 2D with its distance (+0x44) and
 * azimuth (+0x48, 16-bit: 0 ahead, clockwise) fixed for its life. Returns the handle, 0 nothing played. */
uint32_t snd_play_fixed(const uint32_t *alias, int n, float dist, int az16);
void snd_stop(uint32_t handle);
/* snd_stop without waiting for the lock: applied at the next take of it, before anything that take does */
void snd_stop_queued(uint32_t handle);
int snd_playing(uint32_t handle);
float snd_peak(uint32_t handle); /* the loudest source sample since the last call (16-bit scale) */
void snd_set_pos(uint32_t handle, const float *pos);
/* An instance attached to an owner: it follows the owner's position (snd_owner_pos, every step) and, when
 * the record has 016db2d0, stops when the owner goes (snd_owner_gone). subtitle: a script sound event (
 * events: the gags' PlaySound, ContextSensitiveObjectTrigger's ActivationSound, ParticleTrigger's and SoundDefTrigger's
 * sounds), whose start shows the alias's subtitle (flag 1) through the hook below */
uint32_t snd_play_owned(uint32_t alias, const float *pos, const void *owner, int subtitle);
void snd_owner_pos(const void *owner, const float pos[3]);
void snd_owner_gone(const void *owner);
typedef void (*SndSubFn)(uint32_t alias);
void snd_set_subtitle_hook(SndSubFn fn);
/* the lip sync weight of a speaking stream (every 2940 decoded samples of channel 0): 1 with a new one */
int snd_lip(uint32_t handle, float *w);

/* NPC speech: the manager, one entry per speaker
 * (75 at most), three cooldowns and the recently played samples (32). speaker: any stable pointer naming the speaker
 * (its sounds follow it through snd_owner_pos).
 * snd_speech_say, the character's voice line: voice = the
 * archetype's VoiceType (its first 3 characters), type = the line (0 IDLE 1 HIT 2 DEATH .. 0x2a GPFIRE),
 * alias: 0 = "<voice>_<LINE>", else that alias (a HIT-class line), pos = the speaker,
 * dist = its distance to player 0's node (0 without a player). Returns the handle, 0 when refused or not played.
 * snd_speech_scripted, a scripted line (MSGID_PlaySoundOnNPC, character): the
 * alias on the speaker; on stream channels 1..5 it takes the speaker's entry (class 3) and the lip sync.
 * snd_speech_speaker_gone: the speaker destroyed (its handles' weak references cleared); with stop its line is stopped
 * and its entry dropped at once. */
uint32_t snd_speech_say(const void *speaker, const char *voice, int type, uint32_t alias, const float pos[3],
                        float dist);
uint32_t snd_speech_scripted(const void *speaker, uint32_t alias, const float pos[3]);
void snd_speech_speaker_gone(const void *speaker, int stop);
uint32_t snd_speech_handle(const void *speaker);
int snd_speech_class(const void *speaker);
/* the class of the speaker's entry, 0 none */ /* the speaker's entry's handle, 0 none (the lip sync
                                                            source) */
typedef void (*SndLogFn2)(const char *fmt, ...);
void snd_speech_set_log(SndLogFn2 fn); /* the manager's decisions (logging builds) */

/* Per game step: listener (eye position, forward and right vectors), 3D volume and pan, voice ends. */
void snd_update(const float pos[3], const float fwd[3], const float right[3], float dt);

/* Music: event by index, intensity 0..127, latency ms,
 * fade to a fraction of the music volume over ms. */
void snd_music_event(int index);
void snd_music_intensity(int v);
void snd_music_latency(int ms);
void snd_music_fade(float frac, int ms);
/* the combat intensity of (eagl_chars_music_combat: 100 / 60 / 40 / 20, -1 no player) applied when
 * it changes; called every gameplay step after the world step, before snd_update */
void snd_music_combat(int level);
/* the music stopped and off: the random events end and only a new event (a
 * PathFinderTrigger, a restart's music start) brings it back. The original's caller: the in-game menu's opening
 * (game state 3), which GERA doesn't have yet. */
void snd_music_stop(void);
/* the music alone paused / resumed */
void snd_music_hold(int on);
/* the last music event index sent, -1 none: what a checkpoint save keeps and its
 * restore sends again */
int snd_music_last_event(void);

/* Ambient track (AmbientTrack_Start track, volume, position). */
void snd_amb_track(uint32_t alias);
void snd_amb_volume(float v);
void snd_amb_pos(const float *pos);

/* The profile's volumes, 0..1: the SFX master and the music option (1.0 by default). */
void snd_volume(float sfx, float music);
/* the movies' volume (the profile's cinematicVolume x 127 truncated, then / 127 by the player) */
void snd_movie_volume(float v);

/* Mix states (audio.bus): mix = CRC of its name ("HUD_Dialog_Mix" ...) in slot 0..3; the
 * lowest set slot is applied, "Defult_Mix" when none. SoundBussTrigger uses slot 1. */
void snd_mix_set(uint32_t mix, int slot);
void snd_mix_clear(uint32_t mix, int slot);

/* Movies (the shell's player): every game sound held / resumed, and
 * the movie's soundtrack: the SCHl stream inside the .vp6 (f at off: the SCHl chunk; the video chunks between its
 * blocks are skipped), decoded by the feeder, mixed at 0 dB. state: 0 opening, 1 playing, 2 played to its end,
 * -1 none / failed; time: seconds of it played (the video's clock). */
#include <stdio.h>
void snd_stop_all(void);    /* every SndLib sound stopped (not the music or the movie) */
void snd_pause_all(int on); /* the SndLib sounds held and the music paused */
int snd_movie_open(FILE *f, long off, long len);
int snd_movie_state(void);
double snd_movie_time(void);
void snd_movie_diag(char *out, int cap); /* (measurement) see snd.c */
void snd_movie_close(void);              /* before f is closed */
void snd_movie_mute(void);
/* (profile builds) the other threads' waits for the sound lock since the last call: total and longest (us), the waits
 * over 0.5 ms, the locks taken */
/* (diagnostics) SndLib's voice manager since the last call: voices stolen, bank / stream / music-movie starts refused,
 * the most hardware (of 176) and software (of 12) voice records in use at once */
void snd_prof_voices(uint32_t *steal, uint32_t *fail, uint32_t *sfail, uint32_t *xfail, int *hw_max, int *sw_max);
void snd_prof_lock(uint64_t *wait_us, uint32_t *max_us, uint32_t *long_n, uint32_t *n);
void snd_prof_handover(uint32_t *n, uint32_t *timeouts, uint64_t *us); /* (profile builds) the mixer's hand-overs */
/* (profile builds) the mixer's buffers since the last call: count, over their length (lock wait + mix), the longest and
 * the longest lock wait (us); the output gaps over 1.5 buffers and the longest (us) */
/* GERA: silenced at once (a skip); any thread */
void snd_prof_mixer(uint32_t *n, uint32_t *late, uint32_t *max_us, uint32_t *wait_max_us, uint32_t *gaps,
                    uint32_t *gap_max_us);

/* diagnostics: one line per active voice / the music state */
typedef void (*SndLogFn)(const char *line);
void snd_describe(SndLogFn log);
void snd_speech_level_free(void); /* the level's teardown: its state as at the start-up */
#endif
