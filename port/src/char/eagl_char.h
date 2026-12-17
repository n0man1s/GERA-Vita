/* Characters and the first-person viewmodel: skinned EAGL meshes (eagl_skin.c) on EALA::Character skeletons,
 * drawn with the Moh3_Skin_* families' variant 0 as the character draw selects it.
 * Original GERA code. */
#pragma once
#include <stdint.h>
#include <stddef.h>
#include "core/viv.h"
#include "core/eagl_bpd.h"
#include "render/eagl_irr.h"
#include "world/eagl_script.h"
#include "render/eagl_shadow.h"

typedef struct {
    float P[16], V[16]; /* projection and view (OpenGL, column-major) */
    float eye[3];
    float fog_rgb[3], fog_start, fog_end;
    int fog_on;
    float vw, vh; /* viewport, for the viewmodel's projection */
    float fovy;   /* the in-level camera's vertical field of view (degrees) */
} EaglCharView;

typedef void (*EaglCharLog)(const char *line);

/* Loads what the level's characters and the player's first weapon need: the ANIMOBJECTs (skeleton, body / head
 * meshes and textures at three LODs), the NPCs' archetypes and animation sets, the player start's Weapon1
 * (PLAYERWEAPON) and the arms (PLAYERMELEEWEAPON), and the common skin textures. Call with a GL context, while
 * lv is open. bank_path: the level's anim.bnk. Returns 0 on success. */
int eagl_chars_init(const Viv *lv, const uint8_t *lfc, uint32_t lfc_size, const Bpd *bpd, const char *bank_path,
                    EaglCharLog log);
/* (load time) the level's anim.bnk bytes the caller has already read from the same file this load: the next
 * eagl_chars_init copies them instead of reading bank_path again (NULL: it reads the file, as before) */
void eagl_chars_set_bank_bytes(const uint8_t *b, uint32_t n);
/* One game step: the living soldiers (their .bpd NPC instances, from eagl_script_npcs) and the player's camera
 * (feet position, yaw / pitch in GERA's camera degrees, the camera's world position eye (eagl_chars_player_eye),
 * stand = PlayerTuning +0x30, |C| when the arms have no JO_meatShieldCam) for the viewmodel. */
void eagl_chars_level_start(void); /* play begins: the level-start draw (0x14) */
void eagl_chars_update(const void *const *npcs, int n, const float feet[3], float yaw, float pitch, const float eye[3],
                       float stand, float dt);
/* the camera's world position: M160.t = C x (cam_h / stand) - (0, 0, eye_offset), C = the arms'
 * JO_meatShieldCam in their model space as last posed (fallback (0, 0, stand)); world = M160.t in the player's
 * yaw-only frame (right (cos y, sin y), forward (-sin y, cos y)) + the feet */
void eagl_chars_player_eye(const float feet[3], float yaw, float cam_h, float stand, float eye_offset, float out[3]);
/* the player's +0x240 flags as eagl_char.c keeps them; bit 0 (crouched) is set from player.c each step */
uint32_t eagl_chars_player_flags(void);
/* the grenade weapon's gun type (player -> +0x1e4): 0 without a grenade weapon */
int eagl_chars_grenade_type(uint32_t *type);
void eagl_chars_player_set_crouched(int on);
/* the ladder / zip line's player side (eagl_ladder.c): +0x240 bits set / cleared, a telegram to
 * the FirstPersonViewScript (0x15 lower, 0x14 raise, 0x60 the zip line's hands), a sound on the player's node (its
 * handle) and its stop */
void eagl_chars_player_set_flags(uint32_t set, uint32_t clear);
void eagl_chars_fpv_telegram(int id);
int eagl_chars_player_alive(void);           /* health above 0 (always without the player's agent) */
int eagl_chars_player_viper(float *stun_vb); /* the Viper stun +0x11d1 and the stun +0x204 (v-blanks) */
uint32_t eagl_chars_player_sound(uint32_t alias);
void eagl_chars_player_sound_stop(uint32_t handle);
/* the player's movement sound (with no emitter: 2D): Mvmt_<kind>_<material> (kinds: 4..8 Step_Slow ..
 * Step_Run, 15 Step_Land, 16 Step_Ladder), the chosen records' volume x vol and pitch x pitch */
void eagl_chars_player_step_sound(int kind, int material, float vol, float pitch);
/* playback (snd_play_scaled): the first of n aliases with chosen records, scaled, at pos (NULL: 2D) */
/* the game's mix stack (snd_mix_set / snd_mix_clear), for Viper_Hit_Mix (slot 2) */
void eagl_chars_set_mix(void (*set)(uint32_t mix, int slot), void (*clear)(uint32_t mix, int slot));
/* for a request with its distance and azimuth set and no emitter (snd_play_fixed) */
void eagl_chars_set_audio_fixed(uint32_t (*fn)(const uint32_t *alias, int n, float dist, int az16));
void eagl_chars_set_audio_scaled(uint32_t (*fn)(const uint32_t *alias, int n, const float *pos, float vol,
                                                float pitch));
/* weapon factor (standing, single player): with a two-handed right weapon (its gun logic's tuning +0x119),
 * strafe x StrafeSpeedMod (+0xb8) and forward x ForwardSpeedMod (+0xbc); 1 when they apply */
int eagl_chars_player_speed_mods(float *strafe, float *forward);
/* the zoom: the player's FOV now (+0x1f4, a half angle in degrees:
 * the base PlayerCameraFOV x 0.5 over the magnification while zoomed; the camera's while the player holds it), the zoom
 * on (+0x541), its movement scales (1.4 - ScopeStrafe / ScopeForwardSpeedMod; 0 when not zoomed) and the
 * zoom off (the ladder's start) */
float eagl_chars_player_fov(void);
int eagl_chars_player_zoomed(void);
int eagl_chars_player_zoom_move(float *strafe, float *forward);
void eagl_chars_zoom_off(void);
/* 1 when the right hand action would take a weapon pickup (and +0x11d0 tests) */
int eagl_chars_hand_pickup_ready(void);
int eagl_chars_hand_pending(void);
/* one player step's inputs for the viewmodel's graph variables (MovementSpeed, TurnRight, TurnUp): the commanded
 * speed (m/s, before collision), PlayerStrafeSpeed, and the look stick (x right, y up) */
void eagl_chars_vm_input(float cmd_speed, float strafe_speed, float look_x, float look_y, float vb);
/* this player step's weapon buttons: fire (the right trigger) held, reload pressed this step */
/* RT fire, triangle reload, LT left fire */
void eagl_chars_vm_buttons(int fire_held, int reload_pressed, int fire_left_held);
/* melee: the Melee action (0xe0, player) on its press (GERA: a front touch), and this
 * step's share of the turn to the melee target (player, degrees of yaw; vb: the step in v-blanks)
 */
void eagl_chars_melee_button(void);
/* the use button on an offered prompt: telegram 0x1f to the FirstPersonViewScript, kind = the
 * prompt's eUseAnim (the player's +0x4c4) */
void eagl_chars_use_offer(int kind);
int eagl_chars_use_ok(void); /* alive and not +0x240 bit 10 */
float eagl_chars_melee_turn(float vb);
/* the meat shield: the cross button's path (1: the press is taken: a grab
 * 0x35 or, holding a hostage, 0x3b the neck snap); the player update's parts (the approach: an xy the physics
 * step goes to in place of the stick's move, the pitch blend returned as degrees, the pitch limit in
 * degrees, the adrenaline drain; vb in v-blanks, eye the camera's position); the camera's matrix each frame
 * (rows right, forward, up, position; before the shake): the held hostage's frame */
int eagl_chars_meat_use(void);
/* the approach's xy for the physics */
typedef struct {
    int on, divide;
    float xy[2];
} EaglMeatMove;
float eagl_chars_meat_step(float vb, const float eye[3], float pitch, float *pitch_lim, EaglMeatMove *mv);
void eagl_chars_set_player_camera(const float M[16]);
void eagl_chars_draw(const EaglCharView *v); /* soldiers, in the level's depth buffer */
/* (GERA, the soldiers' fixed physics steps) around the frame's whole draw (shadows to HUD):
 * the soldiers' node translations moved to their drawn (extrapolated) positions, then put back */
void eagl_chars_draw_begin(void);
void eagl_chars_draw_end(void);
/* character shadows (eagl_shadow.h): the level's npcshadow PROJECTOR (before the
 * soldiers spawn); per frame, before the draw, the casters' collection, their shadows' render and the slots (returns
 * the slots in use); caster k (scene order) and its shadow; its silhouette into the bound 128 x 128 target */
void eagl_chars_shadow_def(const EaglProjectorDef *d);
void eagl_chars_shadow_gl_init(void);
void eagl_chars_eye_gl_init(void); /* the MRI and hack-reticle programs (at the start-up) */
int eagl_chars_shadow_frame(const EaglShadowView *v);
EaglShadowFrame *eagl_chars_shadow_slots_data(void);
EaglShadow *eagl_chars_shadow(int k);
const EaglShadowCaster *eagl_chars_shadow_caster(int k);
float eagl_chars_shadow_radius(int k);
void eagl_chars_draw_silhouette(int k, const float P[16], const float V[16]);
int eagl_chars_silhouette_box(int k, const float P[16], const float V[16], float box[4]); /* its screen box */
void eagl_chars_draw_viewmodel(const EaglCharView *v); /* arms + weapon, after the level */
/* The NPC guns: one mesh per NPC weapon definition (its ENEMYWEAPON Mesh, "" for none), drawn by the host with the
 * placed-object programs. A gun is a world object attached (mode 3) to the hand's joint: its world matrix
 * the inverse hold point (+0x30) x the joint (+0xb0) x the character (row vectors). */
/* lit: draw variant 4 with irr, the object's irradiance block (c0..c9 of the lit vertex programs: its light volumes and
 * the visible dynamic lights at M's translation); 0: variant 3 */
typedef struct {
    int mesh;
    float M[16];
    int lit;
    float irr[10][4];
} EaglGunDraw;
int eagl_chars_gun_mesh_count(void);
const char *eagl_chars_gun_mesh(int i);
#ifdef THIRDPERSON_EXPERIMENT
/* the MP avatar's gun models: gun mesh i is one of them, built from the avatar map's archive;
 * that archive's level.viv / symbols.rtc paths (0: no MP model) */
int eagl_chars_gun_mesh_mp(int i);
int eagl_chars_avatar_mp_archive(char *viv, size_t nv, char *rtc, size_t nr);
#endif
int eagl_chars_gun_draws(EaglGunDraw *out, int max); /* this frame's shown guns (the used attach slots) */
/* the gun meshes' model-space bounds (host: from the mesh vertices), for the dropped guns' Havok bodies */
void eagl_chars_set_gun_bounds(int i, const float bmin[3], const float bmax[3]);
/* after eagl_chars_update: the dropped guns take their bodies' matrices, then the Havok world steps (eagl_hk.c) */
void eagl_chars_physics(float dt);
/* pickups (and the dump objects): the player's query at the end of its physics step (its proxy's
 * capsule: feet, radius, segment za..zb), the hand action buttons (0xd2 left / 0xd3 right), the player's stats */
void eagl_chars_player_pickups(const float feet[3], float r, float za, float zb, float dt);
void eagl_chars_hand_buttons(int left, int right);
/* the hand buttons held (square / cross) this step, its v-blanks: the hold drop (controller 0xd4 / 0xd5) */
void eagl_chars_hand_hold(int left_held, int right_held, float vb);
void eagl_chars_player_stats(float *hp, float *armor, float *adrenaline);
/* the player's health and armour: the (re)spawn's values from its start object
 * the update's fall timer and heartbeat before the physics step (grounded: the last step's
 * support; vb: the step in v-blanks), the post-physics regeneration, the stick scales for this step (the
 * stun, DeadState), DeadState's end (GERA: the host respawns the player, then calls
 * eagl_chars_player_spawn) and the scripts' invulnerability (+0x240 bit 6) */
void eagl_chars_player_spawn(const void *start_obj);
void eagl_chars_player_step(int grounded, float vb);
void eagl_chars_player_popup(void); /* HUD_PopUp once as a weapon pickup / prompt / hostage comes up */
/* after the player's post-physics pass: the arms follow the player's final camera position */
void eagl_chars_vm_follow(const float eye[3]);
/* the gun's movement sway (player +0x11e0): call (the step's strafe / forward amounts) and the
 * post-physics (after the arms' placement, eagl_chars_vm_follow) */
void eagl_chars_player_sway_move(float strafe, float fwd, float vb); /* vb: the step's v-blanks (60 fps, step60.h) */
/* the camera node's final world matrix this frame (rows right, forward, up, position): its up row is the next step's
 * player spread axis (FireOneShot reads the camera node at +0x90) */
void eagl_chars_set_camera_node(const float M[16]);
void eagl_chars_vm_sway_post(float vb);
void eagl_chars_player_post(float vb);
/* the HUD (eagl_hud.c): the player's variables bound by name, after eagl_hud_load */
void eagl_chars_hud_bind(void);
void eagl_chars_player_move_scale(float vb, float *move, float *look);
int eagl_chars_player_take_respawn(void);
/* DeadState's camera (with +0x1140): 1 and M (rows right, forward, up, position; world) while it runs */
int eagl_chars_player_camera(float M[16]);
float eagl_chars_player_death_time(void); /* (tests) seconds since the death animation started, -1 none */
/* (tests) 1 once, the step the death animation's completion (0x22) came */
int eagl_chars_player_death_anim_end(void);
void eagl_chars_player_invulnerable(int on);
/* the level script's BasicPowerups: spawn a pickup of definition `def` (CRC of the ChildType base name) at M (row
 * vectors), count level, gravity, protected (not Temporary), owner (a script entity, told 0xc1 / 0x50 /
 * PowerupAmmoTaken through the hook); returns a handle or -1 */
int eagl_chars_pickup_spawn(uint32_t def, const float M[16], int level, int gravity, int prot, int owner);
void eagl_chars_pickup_remove(int h);
/* GERA: the debug menu: God Mode (no health or armour lost), Infinite Reserve Ammo (the held and
 * holstered weapons' inventory kept full), Stop Enemy AI (the soldiers held as they are, not updated) */
void eagl_chars_debug_set(int god, int inf_ammo, int freeze_npcs);
/* (Jump to Checkpoint) alive, not on a ladder / zip line (+0x240 bit 10), no hostage */
int eagl_chars_debug_can_warp(void);
int eagl_chars_debug_weapons(uint32_t *type, const char **folder, int max); /* the weapons with a pickup */
int eagl_chars_debug_spawn_weapon(uint32_t type); /* its pickup at the player's feet; 1 made */
/* every unprotected dump object deleted (ClearDumpObjectsTrigger); returns how many */
int eagl_chars_dump_clear(void);
/* NPC gags (CGagState): the level script's side. start: the soldier's director runs the gag (eagl_script_npc_gag);
 * stop: the state left; event: 0x17c / 0xef for the director; user_msg: animation event 0xcb25 (a user message) */
typedef struct {
    void *ctx;
    int (*start)(void *ctx, const void *npc, const char *gag);
    void (*stop)(void *ctx, const void *npc);
    void (*event)(void *ctx, const void *npc, int id);
    void (*user_msg)(void *ctx, uint32_t msg);
} EaglCharGagHooks;
void eagl_chars_set_gag_hooks(const EaglCharGagHooks *h);
/* (GERA_PROF builds) the profiler's section mark, set by main.c; NULL: none */
extern void (*eagl_prof_mark)(const char *label);
/* (profile / logging builds) the load's stage marks (main.c lt_mark) */
extern void (*eagl_chars_load_mark)(const char *what);
/* (profile builds) the characters' load split, one prof.log line */
extern void (*eagl_chars_load_note)(const char *line);
extern void (*eagl_prof_note)(const char *line); /* (profiling builds) a module's own prof.log line */
/* (logging builds) the soldier update's step, for the watchdog */
extern volatile const char *eagl_wd_sol, *eagl_wd_sub;
/* the player start for a save point: the PlayerStart instance with SavePointID == ID == sp, else the first
 * with SavePointID == sp (0 at a level's start) */
const BpdObject *eagl_player_start(const Bpd *b, int sp);
/* the script's EaglNpcGagHost on the soldiers (eagl_script.h): npc = the .bpd NPC instance */
void eagl_chars_npc_start_gag(const void *npc, const char *gag); /* MSGID_StartScriptedGag -> CGagState */
int eagl_chars_npc_gag_anim(const void *npc, const char *ref, int wait);
int eagl_chars_npc_run_to(const void *npc, const float p[3], int direct);
void eagl_chars_npc_gag_flag(const void *npc, int what, int value); /* EAGL_GAG_* (eagl_script.h) */
void eagl_chars_npc_gag_end(const void *npc);
/* the player's side of ScriptedGag{Hide,Show}PlayerWeapon */
void eagl_chars_player_weapon_visible(int visible);
void eagl_chars_set_pickup_hook(void (*fn)(void *ctx, int owner, uint32_t msg), void *ctx);
/* the soldiers' post-physics pass, after eagl_chars_physics */
void eagl_chars_post_physics(void);
/* the collision world for the soldiers' character proxies (their phantoms are added to it) */
struct CollWorld;
void eagl_chars_set_world(struct CollWorld *w);
/* The in-game projection shear: the screen regions start with a y offset of -0.333
 * and the HUD's init sets it again; the viewport
 * copies it into its RH perspective (_32 = -0.333), so the view centre - and the crosshair - sit
 * 0.333 NDC (1/6 of the screen) above the middle. Same on GameCube. GERA draws the level, the characters, the
 * viewmodel and the muzzle effects with it (parity); GL column-major P[9] = -shear. 0 = centred
 * (GERA option, eagl_chars_set_shear). An AnimatedCameraMech with NoCameraSheer = 1 clears it while it is in charge
 * (only 1_91 uses it); GERA has no animated cameras yet. */
#define EAGL_CAM_SHEAR_Y 0.333f
float eagl_chars_shear(void); /* the current y shear (NDC), EAGL_CAM_SHEAR_Y by default */
void eagl_chars_set_shear(float y);
/* log lines: one per soldier drawn (type, LOD, animation, position) and the viewmodel's state */
void eagl_chars_describe(EaglCharLog log);
/* one line: the graph the hands play and their variables */
void eagl_chars_vm_describe(EaglCharLog log); /* diagnostics: one line of the arms' layers and joints */
void eagl_chars_vm_trace(EaglCharLog log, int frame);
/* the game's random generator for the viewmodel script's draws (fidgets) */
void eagl_chars_set_rand(uint32_t (*fn)(void *), void *ctx);
/* the HUD's waypoint arrow: the level's current, drawn waypoint (eagl_script_waypoint) */
void eagl_chars_set_waypoint(int (*fn)(void *ctx, float pos[3], int *type), void *ctx);
/* easy aim (the profile's isAutoAimOn, player every controller step; eagl_easyaim.h; GERA's
 * default profile has it on, a GERA choice). On: the hands' AbleToUseEasyAim guns fire at the nearest seen enemy in the
 * PlayerEasyAimFrustum, the arms lean towards it, and the DYNCROSSHAIR is hidden */
void eagl_chars_set_auto_aim(int on);
/* the profile's difficulty, before the level's load: the DifficultyTuning set (0 Easy,
 * 1 Medium, 2 Hard, 3 Legendary) and the NPCs' hit boxes (1 Easy, 2 Medium, others the full set) */
void eagl_chars_set_difficulty(int d);
int eagl_chars_auto_aim(void);
/* the viewmodel's animation sounds (0xcaf0): play an alias at a position, move a playing one, is it playing */
void eagl_chars_set_audio(uint32_t (*play)(uint32_t, const float *), void (*stop)(uint32_t),
                          void (*set_pos)(uint32_t, const float *), int (*playing)(uint32_t));
/* a stop that need not wait for the sound lock (the impact sounds' oldest); NULL: the stop above */
void eagl_chars_set_audio_stop_queued(void (*stop)(uint32_t));
/* the NPC voices (snd.h: the speech manager and the owner-attached instances); NULL members: logged only */
typedef struct {
    uint32_t (*say)(const void *spk, const char *voice, int type, uint32_t alias, const float pos[3], float dist);
    uint32_t (*scripted)(const void *spk, uint32_t alias, const float pos[3]);
    uint32_t (*play_owned)(uint32_t alias, const float *pos, const void *owner, int subtitle); /* attached */
    void (*owner_pos)(const void *owner, const float pos[3]);
    void (*owner_gone)(const void *owner);
    void (*speaker_gone)(const void *spk, int stop);
    uint32_t (*handle)(const void *spk);
    int (*lip)(uint32_t h, float *w);
    int (*speaking)(const void *spk); /* the class of the speaker's entry, 0 none */
} EaglCharVoice;
void eagl_chars_set_voice(const EaglCharVoice *v);
/* CallOutPlayerLocation's PlayerLocationTriggers (eagl_script_plt_callout / _spent) and a ForceBehavior
 * telegram to a soldier's AI (the squads' CAttackAndTakeNodeGroupsAction) */
void eagl_chars_set_callout(int (*find)(void *ctx, uint32_t *alias), void (*spent)(void *ctx, int plt), void *ctx);
struct EaglAgent;
void eagl_chars_force_behavior(struct EaglAgent *ag, uint32_t crc);
/* a user message on the level's bus (the script's M_USER): the soldiers' MakeInvulnerable / MakeVulnerable */
void eagl_chars_user_message(uint32_t crc);
/* Action_Vanish on a soldier: before the script removes it */
void eagl_chars_npc_vanish(const void *npc);
/* the soldiers' side of the level script's NPC sounds (EaglNpcGagHost): the position, a scripted
 * line (MSGID_PlaySoundOnNPC) and a squad sound */
int eagl_chars_npc_pos(const void *npc, float out[3]);
int eagl_chars_npc_health(const void *npc, float *hp, float *hp_max); /* AI +0xd60 / +0xd64; 0: no soldier */
/* a living squad member: AI health above 0, not held by the player as a meat shield; 0: no soldier */
int eagl_chars_npc_squad_alive(const void *npc);
void eagl_chars_npc_line(const void *npc, uint32_t alias);
void eagl_chars_npc_sound(const void *npc, uint32_t alias);
/* the particle systems (eagl_part.h) for the weapon's muzzle effects; NULL: none */
struct EaglParts;
void eagl_chars_set_particles(struct EaglParts *P);
/* the level's dynamic lights (eagl_light.h): the weapons' muzzle lights, the explosions' light, and the lights the
 * character draw adds to the irradiance block; NULL: none */
struct EaglLights;
void eagl_chars_set_lights(struct EaglLights *L);
/* the level's irradiance volumes and IrradianceVolumeTriggers (for the placed objects' samplers) */
const EaglIrr *eagl_chars_irr(void);
/* LEVELSPECIFICDATA EnableIrradianceAmbience / IrradAmb_ColorR..B / IrradAmb_Near / IrradAmb_Far */
void eagl_chars_set_irr_amb(int on, const float rgb[3], float near_, float far_);
void eagl_chars_free(void);
#ifdef THIRDPERSON_EXPERIMENT
/* the multiplayer avatar in single player (eagl_avatar.inc): its data from one
 * multiplayer map (DATA/2/2_46: level.viv and anim.bnk); the spawn and the node's second pass (feet, yaw in degrees,
 * the player tuning's run forward / backward / strafe and crouch forward / backward / strafe speeds), the turn
 * (radians, GERA's yaw sense), the debug menu's draw mode (0 off, 1 body, 2 body and head) */
void eagl_chars_avatar_spawn(const float feet[3], float yaw_deg, const float speeds[6]);
void eagl_chars_avatar_post(const float feet[3], float yaw_deg, const float speeds[6]);
void eagl_chars_avatar_turn(float a);
void eagl_chars_avatar_mode(int m);
int eagl_chars_avatar_get_mode(void);
int eagl_chars_avatar_loaded(void);
/* the debug menu's experimental Third Person camera (eagl_avatar.inc; not saved): on, the
 * avatar runs and is drawn with its head. _cam_step: the multiplayer death camera's step in the player's
 * post-physics pass, before the avatar's second pass (v-blanks). _camera: the first-person view in M (rows right,
 * forward, up, position) replaced by the shoulder view or the death camera; 1 when replaced (the view is then viewport
 * -1's: no arms or first-person muzzle effects, the player's own tracers drawn) */
void eagl_chars_avatar_third_person(int on);
int eagl_chars_avatar_get_third_person(void);
void eagl_chars_avatar_cam_step(float vb);
int eagl_chars_avatar_camera(float M[16], float vb);
/* the drawing camera's viewport is the player's own (1, as always in the campaign) or -1 (0: the Third Person / death
 * camera): the player's own tracers draw only in the latter */
void eagl_chars_set_view_own(int own);
#endif
/* eBinding_AnimatedMech's CAnimObject (a LIGHTANIMOBJECT; 1_40's commando ropes): made at the instance's
 * position with its AnimGraph ("file:entry") playing (BasicAnimatedObject's Enter); a handle, -1 when its type
 * is missing. Updated and drawn with the characters; gone with the level and its restart. */
int eagl_chars_animobj_new(const char *name, const char *crp, const float pos[3], const float rot[9],
                           const char *graph);
void eagl_chars_animobj_free(int h);
/* the checkpoint (eagl_ckpt.h): the level restart (soldiers, projectiles, pickups
 * gone; the player made again at `start`'s values), the player's carry-over */
/* {type, clip, ammo}: right, left, holstered, grenade */
typedef struct {
    float health, armor, eye;
    int32_t w[4][3];
} EaglCkptCarry;
void eagl_chars_restart(const void *start);
/* DeadState's screen fades: out_vb > 0 a fade to argb over out_vb v-blanks, held; out_vb < 0 a flash,
 * -out_vb out then in_vb back */
const char *eagl_chars_common_str(const uint8_t *lfc, uint32_t size, const char *name); /* COMMONDATA's string */
void eagl_chars_set_screen_fade(void (*fn)(uint32_t argb, float out_vb, float in_vb));
void eagl_chars_carry_save(EaglCkptCarry *cc);
void eagl_chars_carry_restore(const EaglCkptCarry *cc);
/* the carry-over from the previous level, as the start's CarryOver* flags ask (its Player object) */
void eagl_chars_carry_restore_level(const EaglCkptCarry *cc, const BpdObject *start);
/* soldiers' movement (eagl_move.c): the level's loco.dat, the floor query their feet follow (GERA assumption: the
 * collision floor between ztop and zbot; returns 1 with *z), and what a behaviour would ask for */
struct EaglLoco;
void eagl_chars_set_loco(const struct EaglLoco *l);
struct EaglNav;
void eagl_chars_set_nav(const struct EaglNav *n); /* the AI navigation mesh, for the path finder (eagl_path.c) */
void eagl_chars_set_ground(int (*fn)(float x, float y, float ztop, float zbot, float *z));
/* perception (eagl_percept.c): the AI sight ray (1 = blocked), each soldier's encounter (index and Team, -1 none)
 * and the encounters' start */
void eagl_chars_set_sight(int (*fn)(void *ctx, const float a[3], const float b[3]), void *ctx);
void eagl_chars_set_sight_skip(int (*fn)(void *ctx, const float a[3], const float b[3], int skip_obj), void *ctx);
void eagl_chars_set_npc_encounter(int (*fn)(void *ctx, const void *npc, int *team), void *ctx);
/* the encounter's Team written back (an ally encounter turned hostile by PlayerShotFriendly) */
void eagl_chars_set_encounter_team_fn(void (*fn)(void *ctx, int enc, int team), void *ctx);
/* the death traps. Action_UseInteractiveObject's scheduler (the level script's,
 * eagl_script.h eagl_script_uio_*): ctx is passed back */
typedef struct {
    void *ctx;
    float (*weight)(void *ctx, const void *npc);
    int (*claim)(void *ctx, const void *npc, float spot[3]);
    void (*use)(void *ctx, const void *npc, int trig);
    const char *(*anim)(void *ctx, int trig, int exit);
    uint32_t (*alias)(void *ctx, int trig);
} EaglCharsUio;
void eagl_chars_set_uio(const EaglCharsUio *h);
/* the script's EaglTrapHost, the soldiers' and the player's side: see eagl_script.h for each */
int eagl_chars_trap_npc(const void *npc, int *team, float pos[3], int *uio_ok, int *uio_running);
void eagl_chars_npc_uio_cancel(const void *npc);
int eagl_chars_npc_shape(const void *npc, float a[3], float b[3], float *r);
/* telegram 0xd9 (DirectDamageTrigger): damage, DamageType, the instagib byte, the death sound, the trigger's position
 */
/* attacker: the record's +0xc */
void eagl_chars_npc_direct(const void *npc, float damage, int type, int attacker, const char *trig);
void eagl_chars_player_direct(float damage, int type, int instagib, uint32_t death_sound, const float src[3],
                              const char *trig);
/* VaporizeNPCTrigger (on the soldier; the player's 0x2e kill) */
void eagl_chars_npc_vaporize(const void *npc, uint32_t pfx, int deathtrap, int by_player);
void eagl_chars_player_vaporize(void);
/* the player's collidable as a capsule (the proxy: feet + r + 0.05 .. feet + r + 1.0, radius ClsnRadius) */
int eagl_chars_player_shape(float a[3], float b[3], float *r);
/* the player's own death camera (+0x1218 / +0x121c; -1: the computed camera steps, else
 * CameraAttachNode #index of). Only a collidable DirectDamageTrigger tick of 500 or more reaches it in single
 * player (DeadState's own call needs the avatar); no campaign trigger does: logged, not ported */
void eagl_chars_player_death_camera(int index);
/* an encounter's investigate point (eagl_script_enc_threat_point), for the soldiers' 0x65 / 0x66 handlers */
void eagl_chars_set_threat_point(int (*fn)(void *ctx, int enc, float out[3]), void *ctx);
/* an encounter's CommandPoint <EncounterName>_CP_<letter> (eagl_script_enc_cmd_point), for the patrols */
void eagl_chars_set_cmd_point(int (*fn)(void *ctx, int enc, int letter, float out[3]), void *ctx);
/* a noise (eagl_hear.h types) from a GERA owner id (the player's node, a soldier's index; others: no source)
 */
void eagl_chars_noise(int owner, const float pos[3], int type, float radius);
/* a soldier's squad AI (eagl_squad.h; the script's SquadDef, eagl_script_npc_squad) */
struct EaglSquadAI;
void eagl_chars_set_npc_squad(struct EaglSquadAI *(*fn)(void *ctx, const void *npc), void *ctx);
/* one line per soldier: its state, behaviour, aggression / pressure and claimed node */
void eagl_chars_ai_describe(EaglCharLog log);
void eagl_chars_encounter_start(int enc, int team, int aware);
void eagl_chars_percept_describe(EaglCharLog log); /* every soldier's target object and the encounters' tables */
int eagl_chars_soldier_count(void);
const char *eagl_chars_soldier_name(int i);
int eagl_chars_soldier_pos(int i, float p[3], float *facing);
int eagl_chars_soldier_joint(int i, const char *joint, float p[3]); /* (tests) the joint's world position */
/* RunToPoint(Direct): 1 moving, 0 no path */
int eagl_chars_soldier_move(int i, const float dest[3], float stance, int direct);
void eagl_chars_soldier_describe(int i, EaglCharLog log);
/* test hooks: post a request to the soldier's character action (4 = fire); its action state (-1 none), AI mode
 * and whether it sees its target */
int eagl_chars_soldier_request(int i, int id);
int eagl_chars_soldier_state(int i, int *mode, int *has_target);
float eagl_chars_player_health(void); /* (tests) */
/* the music's combat intensity (100 / 60 / 40 / 20; -1 no player) with the player node at pos */
int eagl_chars_music_combat(const float pos[3]);
int eagl_chars_soldier_shots(int i);
/* projectiles: the world's triangles for the bullets' ray cast (coll_layer_ray), and counters (spawned; live, hits,
 * spawns refused by the full pool) */
void eagl_chars_set_world_ray(int (*fn)(void *ctx, const float a[3], const float b[3], uint32_t layer, float *f,
                                        float n[3]),
                              void *ctx);
/* the placed objects' scripts: bullet(ctx, object, record) for a bullet hitting an object's triangles (the world ray's
 * comp -10 - object), returning 1 when the object took it; expl(ctx, record) the explosion's placed-object targets,
 * returning how many took damage */
void eagl_chars_set_object_hooks(int (*bullet)(void *ctx, int obj, const EaglObjHit *h, const float dir[3]),
                                 int (*expl)(void *ctx, const EaglExplosion *e), void *ctx);
/* the explosions' occlusion ray: the nearest hit on the layer, the triangles of object skip_obj left out */
void eagl_chars_set_world_ray_skip(int (*fn)(void *ctx, const float a[3], const float b[3], uint32_t layer,
                                             int skip_obj, float *f, float n[3]));
/* for a record from elsewhere (a mechanic's blast): the soldiers, the player, then the placed objects */
void eagl_chars_explode(const EaglExplosion *e);
/* an ImpactParticleSystemTuning (its name's CRC) at pos facing n */
void eagl_chars_impact_fx(uint32_t tuning, const float pos[3], const float n[3]);
/* a hit's sector from its direction against an object's forward (row 1) and right (row 0) */
int eagl_chars_hit_sector(const float dir[3], const float fwd[3], const float right[3]);
/* the bullets' fly-by distortion: called with the BulletDistortion instance's matrix (row
 * vectors: scale(1, len, 1) x the bullet's matrix, translation at its earlier position) when a Distortion bullet passes
 * the camera closely */
void eagl_chars_set_distortion(void (*fn)(void *ctx, const float M[16], float len), void *ctx);
/* the bullets' cast with the hit triangle's material (-1 none), the shared .cdb's material table (the file: header
 * +0x10 count, +0x14 the 16-byte records) and the audio's alias test, for the world impacts */
/* the thrown objects' world ray with the hit's owner (comp as eagl_chars_set_world_ray_mat's; part a moving triangle's
 * collision part) and a placed object's part frame now (0: gone), for the sticking detonator charges */
void eagl_chars_set_thrown_world(int (*ray)(void *ctx, const float a[3], const float b[3], uint32_t layer, float *f,
                                            float n[3], int *mat, int *comp, int *part),
                                 int (*part_frame)(void *ctx, int obj, int part, float M[16]));
void eagl_chars_set_world_ray_mat(int (*fn)(void *ctx, const float a[3], const float b[3], uint32_t layer, float *f,
                                            float n[3], int *mat, int *comp));
void eagl_chars_set_materials(const uint8_t *shared_cdb, uint32_t size);
int eagl_chars_material_sound(int m); /* the material record's movement-sound material (+6) */
void eagl_chars_set_alias_query(int (*has_alias)(uint32_t alias));
/* the script's ParticleAreas for the bullets (eagl_script_parea_ray / eagl_script_parea_bullet) */
void eagl_chars_set_areas(int (*ray)(void *ctx, const float *a, const float *b, float *frac),
                          void (*hit)(void *ctx, int area, const float *pos, uint32_t *sound, uint32_t *fx), void *ctx);
/* every soldier not yet destroyed (dead ones too): .bpd NPC instance, proximity point (3 floats; a ragdoll's chest),
 * knocked back (AI mode 5); at most max; returns the count */
int eagl_chars_npc_positions(const void **npc, float *pos, uint8_t *knock, int max);
/* the player's gun logics, the shells and the new dump objects as type-2 proximity rows for eagl_script_obj_proximity
 * (eagl_char.c), appended from n on; the new n */
int eagl_chars_entities(uint32_t *key, float *pos, uint8_t *upd, int n, int max);
/* every soldier not yet destroyed (dead ones too): id, position, alive (health > 0, not fatal), knocked back (AI mode
 * 5) */
int eagl_chars_npc_proximity(const void **npc, float *pos, uint8_t *alive, uint8_t *knock, int max);
int eagl_chars_bullet_stats(int *live, int *hits, int *full);
/* the bullet tracers (bucket 0x0d, drawn): one quad each (a triangle strip v[0..3], uv (0,0)
 * (0,1) (1,0) (1,1), colour 0x80ffffff), its heap key, and its texture: eagl_chars_tracer_texture(tex) (0 the level's
 * BulletTracer; another index a gun's TracerTexture, "" when it has none). cam, fwd, up: the drawing camera's
 * position (+0xa0) and world rows 1 and 2. out NULL: the bullet pool's size */
typedef struct {
    uint32_t key;
    int tex;
    float v[4][3];
} EaglTracerDraw;
int eagl_chars_tracers(EaglTracerDraw *out, int max, const float cam[3], const float fwd[3], const float up[3]);
const char *eagl_chars_tracer_texture(int i); /* NULL past the last */
/* the game step's destructor-queue flush (before the world update): last step's released bullets go */
void eagl_chars_world_begin(void);
int eagl_chars_soldier_health(int i, float *health, float *armor); /* 1 when dead */ /* shots fired by its guns */
/* the soldiers' destruction after MarkForDestroy: fn(ctx, the .bpd NPC instance) sends MSGID_IDied to its
 * spawner (eagl_script_npc_destroyed), whose removal then takes the soldier out */
void eagl_chars_set_destroy_hook(void (*fn)(void *ctx, const void *npc), void *ctx);

/* bullet impacts' decals (the decal manager, eagl_decal.h): type = the material's DECAL ObjectType, n the
 * hit normal, v the projectile's velocity, hit the point; returns 1 when made */
void eagl_chars_set_decal_hook(int (*fn)(uint32_t type, const float n[3], const float v[3], const float hit[3]));

/* the vehicle weapons (eagl_vehicle.c): a Weapon .crp's tuning and a shot (muzzle flashes at the
 * joint matrix Mj, the projectile) */
int eagl_chars_weapon_tuning(const char *crp, float *speed, uint32_t *btype, int *proj, uint32_t *key);
void eagl_chars_stats_weapons(void); /* the stats tracker's weapon records (after eagl_stats_reset) */
/* muzzle flashes alone: made before the shot's draws */
void eagl_chars_muzzle_flashes(const uint32_t *flash, int nflash, const float Mj[16]);
float eagl_chars_player_hit_centre(void); /* the player's bullet capsule centre above its feet (r + 0.525) */
int eagl_chars_vehicle_shot(uint32_t btype, uint32_t key, int proj, int owner_obj, const float pos[3],
                            const float dir[3], float speed, uint32_t layer, int allow_decal, const uint32_t *flash,
                            int nflash, const float Mj[16],
                            int hacker); /* hacker: the turret's hacker (eagl_veh_hacker), -1 none */
/* a vehicle composite as a thrown object's owner: its vehicle AI for the explosion's attacker team and
 * hearing source; NULL for a composite without one (turrets, tanks) */
struct EaglAgent;
void eagl_chars_set_object_ai(struct EaglAgent *(*fn)(int obj));
/* a placed object's position (KillsOnImpact's [8..10]) and whether it is a CharacterProxy object (its box is a
 * phantom without an owner: bullets go through it, missing what lies behind it in that step) */
void eagl_chars_set_object_queries(void (*pos)(int obj, float p[3]), int (*ghost)(int obj));
/* an object's kill credit (eagl_objects_credit: 1 + a player's index, 0 none): KillsOnImpact's [2] */
void eagl_chars_set_object_credit(int (*credit)(int obj));
/* the KillOnImpactComponents' contact test (eagl_koi_contact): the number of components that kill on the touched
 * composite (a proxy's contact with Havok body hk, 0x7b / 0x7c) */
void eagl_chars_set_kill_on_impact(int (*contact)(int hk, const char **name));

/* the eye powers' player side (eagl_eye.c): the host's sound mixes and the level script's hack callbacks in base, the
 * character side filled in here */
#include "char/eagl_eye.h"
void eagl_chars_eye_host(const EaglEyeHost *base);
/* the layer-4 closest-hit ray clear of the world, the soldiers' capsules and the eye
 * shields' spheres (the EM hack's turret line) */
int eagl_chars_hack_clear(const float a[3], const float b[3]);
/* the EM hack's reticle (bucket 0x1c) and its On particles.
 * The host gives the reticle's other entries, after the soldiers' guns: the EyePowerGroup mechs (the map
 * value [0], Range) then the EyeSensitive turrets: each one box (its model's local box and its
 * world matrix), flags a (the target: only while none is flagged yet, *found) and c (a turret of team 1). pos: the
 * switch's / turret's position for the On particles (fn with out == NULL, max 0: returns 1 and fills pos). */
typedef struct {
    float M[16], mn[3], mx[3], range;
    uint8_t a, c;
} EaglHackObj;
void eagl_chars_set_hack_objs(int (*fn)(void *ctx, int trig, int tur, int *found, EaglHackObj *out, int max,
                                        float pos[3]),
                              void *ctx);
void eagl_chars_draw_hack_reticle(const EaglCharView *v); /* bucket 0x1c */
int eagl_chars_player_dead_flag(void);
void eagl_chars_set_prompt_host(int (*state)(void *ctx, int *hack, uint32_t *text), void (*drop)(void *ctx), void *ctx);

/* the player's move sticks as the original stores them (+0x2a4 / +0x2a8; 0 with the flags 0x800 / 0x10), for the
 * Magnetic Field's throw */
void eagl_chars_set_player_move(const float mv[2]);
