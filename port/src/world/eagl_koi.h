/* KillOnImpactComponent (class registration: create, pool). Original GERA code.
 *
 * The definition (one per .bpd object, 0x18 bytes; kept in the multimap by its
 * ObjectDefBinding's CRC): +4 ObjectDefBinding, +8 StartKillPlayerOnContactMsg, +0xc EndKillPlayerOnContactMsg
 * (CRCs: "" is 0), +0x10 the .bpd object, +0x14 StartKillOnContact (int != 0). AttachJoint is read
 * again from the object at every contact. The definitions are destroyed with the level and at the
 * restart and made again from the level's data, so +0x14 is StartKillOnContact again.
 *
 * The instance (0x60 bytes, its state machine): one per composite whose
 * ChildType names the definition, made with it by the SCO (def: the
 * pool, else the heap; KillOnImpactComponentMax is in no level's data), +0x48 the definition, +0x4c the
 * composite (+0xd4). Its Enter registers two user messages with the bus: the
 * start one (+0x28) -> (definition +0x14 = 1), then the end one (+0x38) -> (+0x14 = 0). So the switch
 * is the DEFINITION's: two composites on one definition (1_81's pistons) are armed and disarmed together.
 *
 * Its message map (built at start-up): 0x79 ->,
 * 0x7a ->, 0x7b -> (the player's contact), 0x7c -> (an NPC's contact). No other class takes
 * 0x79..0x7c. The composite's target (+0x108, the bus listener +0xec) forwards a
 * message to every component (+0x198).
 *  - 0x79 / 0x7a: the composite's animation events 0xcb2f / 0xcb30 (on the owner).
 *  - 0x7b: the player's processConstraintsCallback, for every constraint whose manifold point is a rigid body
 *    with property 1 whose is not 0 (a bone proxy: +0x128 = the composite +0xd4; -> the composite):
 *    {contact: +8 the player's phantom's property-1 owner, +0xc the bone proxy's = +0xdc, its bone's CRC}.
 *  - 0x7c: the NPC listener, the same test, when the NPC phantom's owner is a character with an AI
 *    whose (+0xd60, the health copy) is above 0.
 * Both contact handlers run only while definition +0x14 is set and, when AttachJoint is not "", the contact's bone is
 * that joint; then the 0x2e telegram {10000, application 2, type -1, WEAPON_TYPE_Deathtrap}:
 *  -: [4] 2, flags | 1 (the blast death), straight to on the player;
 *  -: [4] 0, the sector 1, flags & ~1, the normal (0, 0, -1), [2] player 0's telegram target (not in game type 4), to
 * the character's target; then
 *    the character's (its fade out, unless one has started). */
#pragma once
#include <stdint.h>
#include "core/eagl_bpd.h"

typedef struct {
    void *ctx;
    void (*log)(const char *line);
    int (*obj_of_inst)(void *ctx, uint32_t inst); /* the .bpd instance's placed object, -1 */
    int (*alive)(void *ctx, int obj);             /* the composite exists (so its instance does) */
    /* the object's part whose Havok body is hk: 1 and its bone's CRC (EaglJoint.hash: joint record +0x48;
     * 0 for a part on no bone), 0 when hk is none of its parts */
    int (*part)(void *ctx, int obj, int hk, uint32_t *bone_crc);
} EaglKoiHost;

/* the definitions and their composites; returns the composites */
int eagl_koi_load(const Bpd *b, const EaglKoiHost *host);
void eagl_koi_reset(void);
int eagl_koi_has(int obj);
/* a user message on the bus: every instance is a bus listener with the two registrations of
 * its Enter; 1 when it was one of them */
int eagl_koi_user(uint32_t crc);
/* the composite's animation event 0xcb2f (on = 1, telegram 0x79) / 0xcb30 (on = 0, 0x7a) */
void eagl_koi_event(int obj, int on);
/* a character proxy's contact with Havok body hk (0x7b / 0x7c): the number of the touched composite's components that
 * kill (armed, and the joint matches); *name the composite's (for the log) */
int eagl_koi_contact(int hk, const char **name);
void eagl_koi_describe(void (*log)(const char *line));
uint32_t eagl_koi_joint(int obj); /* its (first) component's AttachJoint CRC, 0 none */
int eagl_koi_armed(int obj);      /* its (first) component's definition +0x14 */
void eagl_koi_level_free(void);   /* the level's teardown: its state as at the start-up */
