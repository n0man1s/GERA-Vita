/* The use prompt the player keeps (copies the record a trigger sends with 0x1f5 into the player's +0x4c0 ..
 * +0x524; 0x1f6 withdraws it). Shared by the level script (the triggers that send it) and the player's ladder / zip
 * line (eagl_ladder.c), which reads it when the FirstPersonViewScript gets 0x1f7. Original GERA code. */
#pragma once
#include <stdint.h>
typedef struct {
    uint32_t text;            /* +0x4c0: the ToyboxTextKey (the original keeps the text table's handle) */
    int type;                 /* +0x4c4: the record's +4: a CSO's eUseAnim; 3 a zip line, 4 a ladder */
    float row1[3];            /* +0x4e0: the record's matrix row 1 (its +0x4d0 matrix): the ladder's facing */
    int32_t path;             /* +0x510 PathID */
    int32_t step;             /* +0x514: the ladder's StepSound + 1 (0x28 when below 0), its footsteps' material */
    uint32_t mount, dismount; /* +0x518 / +0x51c: the zip line's Zipline_Mount_Start / Zipline_Dismount_End */
    uint8_t rail;             /* +0x520 IsRailSlide */
    float speed;              /* +0x524 SpeedMultiplyer */
} EaglPrompt;
