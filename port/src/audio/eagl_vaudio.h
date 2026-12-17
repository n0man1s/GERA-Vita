/* The VehicleAudioComponent (component, its state; definition /
 * factory, pools VehicleAudioComponentMax of 0xf0 bytes): the engine, rotor and motor loops of the composites
 * (SkeletalCompositeObjects, the BasicDoors' children): lifts, elevators, pistons, blast doors, drones, helicopters,
 * Ospreys, tanks, APCs, the omen device, and the destruction sound of the composite turrets and vehicles.
 *   Init: DestructionMessage -> a handler of that message (comp +0xd0); PivotJoint -> its bone proxy
 *     (the owner interface: the composite's proxy of that joint; "" none) -> MovementSoundEnabled, the
 *     2-update countdown.
 *   Update (the composite's, v-blanks): only with a player; the proxy's position into
 *     the velocity tracker (comp +0x30:, four steps' mean); the sound's update, or at the
 *     countdown's end its start (the tuning from the component: VehicleType, SpeedFactor / NominalSpeed,
 *     TiltFactor / NominalTilt, DopplerFactor, SoundTransitionTime / MaxIdleSpeed / MinMoveSpeed, MaxAccelThreshold /
 *     MinAccelThreshold; the proxy's position, up axis (its matrix row 2) and velocity: snd_vehicle.h).
 *   The DestructionMessage: the sound stopped, then "Veh_<VehicleType>_Destroy" at the proxy (2D without one).
 *   The (the composite destroyed): the sound stopped.
 * Original GERA code. */
#pragma once
#include <stdint.h>
#include "core/eagl_bpd.h"

typedef struct {
    void *ctx;
    void (*log)(const char *line);
    int (*obj_of_inst)(void *ctx, uint32_t inst); /* the .bpd instance's placed object, -1 */
    int (*alive)(void *ctx, int obj);
    int (*joint)(void *ctx, int obj, const char *name);             /* the composite's joint, -1 */
    int (*joint_world)(void *ctx, int obj, int joint, float M[16]); /* rows: right, forward, up, translation */
    void (*sound)(void *ctx, uint32_t alias, const float *pos);     /* at pos (NULL: 2D) */
} EaglVaudioHost;

int eagl_vaudio_load(const Bpd *b, const EaglVaudioHost *host); /* the components made (one per owner instance) */
void eagl_vaudio_reset(void);                                   /* every component gone (its sound stopped) */
int eagl_vaudio_has(int obj);
/* the components' update (v-blanks); player: a player exists (game-state test) */
void eagl_vaudio_step(float vblanks, int player);
/* a message (CRC) to the composite's components: 1 when a DestructionMessage handler took it */
int eagl_vaudio_message(int obj, uint32_t crc);
void eagl_vaudio_level_free(void); /* the level's teardown: its state as at the start-up */
