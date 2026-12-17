/* GERA: vehicle sounds (the engine loops of VehicleAudioComponent, eagl_vaudio.h).
 * Original GERA code.
 *
 * The request carries the vehicle's type and tuning and, each
 * update, its position, up axis and velocity. makes a record from it in the
 * speech manager's vehicle list (64 records, handles from 1 at every sound reset); the original updates
 * one and runs its step stops its three instances and frees it.
 *
 * The step: the listener (player 0), the acceleration check (a Move_Accel / Move_Decel one-shot when
 * the speed changes by more than MaxAccelThreshold in one update, while a loop plays), then the state: 0 waiting for
 * the listener within 300 m, 1 the Idle_LP or Move_LP loop (MaxIdleSpeed / MinMoveSpeed hysteresis), 2 a crossfade of
 * SoundTransitionTime from the old loop to the new (2 v-blanks per update). Every
 * play and update gives the instances the listener's azimuth and distance (+0x48 / +0x44); the
 * loops also the pitch of (speed, tilt and Doppler) times their records' mean pitch, and their mean volume
 * times the fade. The aliases are "Veh_<VehicleType>_<Idle_LP | Move_LP | Move_Accel | Move_Decel>" (the zone
 * suffix of +0x80bc never applies: it is always 0). */
#ifndef SND_VEHICLE_H
#define SND_VEHICLE_H
#include <stdint.h>

typedef struct {
    char type[32];                /* +0x44: VehicleType (31 characters) */
    float speed_f, nom_speed;     /* +0x64 SpeedFactor, +0x68 NominalSpeed */
    float tilt_f, nom_tilt;       /* +0x6c TiltFactor, +0x70 NominalTilt (degrees) */
    float doppler;                /* +0x74 DopplerFactor */
    float trans_t;                /* +0x78 SoundTransitionTime (seconds) */
    float max_idle, min_move;     /* +0x7c MaxIdleSpeed, +0x80 MinMoveSpeed (<= max_idle) */
    float max_acc, min_acc;       /* +0x84 MaxAccelThreshold (>= min_acc), +0x88 MinAccelThreshold */
    uint8_t flags;                /* +0x8c: 1 position, 2 up axis, 4 velocity set */
    float pos[3], dir[3], vel[3]; /* +0x90, +0xa0 (default (0, 0, 1)), +0xb0 */
} SndVehParams;

void snd_veh_params_init(SndVehParams *p);
void snd_veh_set_type(SndVehParams *p, const char *type);
void snd_veh_set_speed(SndVehParams *p, float factor, float nominal);
void snd_veh_set_tilt(SndVehParams *p, float factor, float nominal);
void snd_veh_set_doppler(SndVehParams *p, float f);
void snd_veh_set_idle(SndVehParams *p, float trans, float max_idle, float min_move);
void snd_veh_set_accel(SndVehParams *p, float max_acc, float min_acc);
void snd_veh_set_pos(SndVehParams *p, const float pos[3]);
void snd_veh_set_dir(SndVehParams *p, const float dir[3]);
void snd_veh_set_vel(SndVehParams *p, const float vel[3]);

uint32_t snd_veh_create(SndVehParams *p);        /* the handle, 0 none */
int snd_veh_update(SndVehParams *p, uint32_t h); /* (1: no such record) */
int snd_veh_stop(uint32_t h);                    /* (1: no such record) */
void snd_veh_reset(void);                        /* and the handle count 1 */

/* The listener of (player 0's node, its matrix): the feet, the yaw frame of
 * GERA's player node (as eagl_char.c's pl_node_frame) and this step's translation (+0x70 - +0x140). on 0: none (the
 * vehicles stay out of range). */
void snd_veh_listener(int on, const float pos[3], float yaw_deg, const float disp[3]);

/* The SndLib side, implemented by snd.c (a host test supplies its own): an alias's records chosen (with
 * draws: pitch +0x10 4.12, volume +0x18), started with the instance fields set (pitch, volume and maximum when setpv;
 * always azimuth, distance), updated the same way
 * stopped, and whether any of its instances still plays (the stop callback
 * clears the record's slot). */
typedef struct {
    int rec;
    float vol;
    int pitch;
} SndVehPick;
int snd_vehi_choose(uint32_t alias, SndVehPick *out, int max);
uint32_t snd_vehi_start(const SndVehPick *p, int n, int setpv, int pitch, float vol, int az, float dist);
void snd_vehi_set(uint32_t h, int setpv, int pitch, float vol, int az, float dist);
void snd_vehi_stop(uint32_t h);
int snd_vehi_playing(uint32_t h);
void snd_veh_level_free(void); /* the level's teardown: its state as at the start-up */
#endif
