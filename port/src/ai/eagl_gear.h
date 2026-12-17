/* GEARS rule scripts (.grs), the AI scripting an Encounter runs (its GEARBox field). Original GERA code; the
 * format and the rule table follow the engine's reader (header, objects
 * arguments, rule table). The rules are run by eagl_script.c. */
#pragma once
#include <stdint.h>

/* the classes the level data uses (every other class is kept as GC_OTHER and only logged) */
enum {
    GC_OTHER,
    GC_RESULT,
    GC_AND,
    GC_OR,
    GC_NOT,
    GC_NOR,
    GC_NAND,
    GC_ALWAYS,
    GC_ONINIT,
    GC_ONDESTROY,
    GC_ONMSG,
    GC_ONUSERMSG,
    GC_CMPINT,
    GC_NUMINSQUAD,
    GC_SQUADHEALTH,
    GC_SQUADSHIELDS,
    GC_ENCHEALTH,
    GC_TIMERSTATE,
    GC_PLAYERINVOL,
    GC_HASWEAPON,
    GC_SPAWNSQUAD,
    GC_CREATEENC,
    GC_DESTROYENC,
    GC_SETINT,
    GC_SETSTR,
    GC_INTMATH,
    GC_RANDINT,
    GC_ENABLERULE,
    GC_CREATETIMER,
    GC_RESETTIMER,
    GC_SENDUSER,
    GC_SENDMSG,
    GC_DEBUG,
    GC_ATTACKTAKE,
    GC_REPLACENG,
    GC_ADDDELNG,
    GC_PLAYSQ
};
/* argument properties (PNumChunks / P<k>IsLiteral / P<k>Value) */
enum {
    GP_SQUAD,
    GP_ENC,
    GP_TRIGGER,
    GP_PLAYER,
    GP_NUMGUYS,
    GP_PERCENT,
    GP_HEALTH,
    GP_SHIELD,
    GP_TIMER,
    GP_TESTTIME,
    GP_TIMEOUT,
    GP_MSGPOST,
    GP_MSGID,
    GP_MSGGROUP,
    GP_TEXT,
    GP_SOURCE,
    GP_DEST,
    GP_ARG0,
    GP_ARG1,
    GP_MIN,
    GP_MAX,
    GP_RULE,
    GP_ENABLE,
    GP_EXEC,
    GP_GBNAME,
    GP_OPERATOR,
    GP_ISADV,
    GP_SOUND,
    GP_NG0,
    GP_COUNT = GP_NG0 + 10
};
enum { GT_STRING = 0, GT_BOOL = 1, GT_INT = 2, GT_FLOAT = 3 };

typedef struct {
    uint8_t lit, type;
    int32_t i;
    float f;
    const char *s;
} GearChunk;
typedef struct {
    const GearChunk *c;
    int n;
} GearArg; /* n == 0: the property is missing */

typedef struct {
    int cls;
    const char *clsname, *name;
    int op;            /* comparison 0 '=', 1 '!=', 2 '<', 3 '<=', 4 '>', 5 '>=', -1 none */
    int negate;        /* PlayerIsInTriggerVolume: Operator is not "INSIDE" */
    uint32_t msgid;    /* OnMessage: MessageID; OnUserMessage: CRC-32 of MessageID */
    int latch;         /* OnMessage / OnUserMessage: a message arrived */
    int *ref, nref;    /* CResult predicates / logic-op operands: object indices, -1 = not found */
    const char **refn; /* their names */
    int *act, nact;    /* CResult actions */
    int dof, dofe;     /* CResult DisableOnFire / DisableOnlyForExecutor */
    GearArg arg[GP_COUNT];
} GearObj;

typedef struct {
    int pred, res, idx;
    const char *pname;
} GearNode; /* a rule: one predicate of one result */
/* the rules of one predicate, nodes[first .. first+n) */
typedef struct {
    int pred, first, n;
    const char *name;
} GearGroup;

typedef struct {
    /* the .grs file; GearboxInfo Name */
    char file[64];
    const char *name;
    GearObj *o;
    int no;
    GearNode *node;
    int nnode;
    /* in predicate-name order */
    GearGroup *group;
    int ngroup;
    uint8_t *bits; /* rule enabled, per node (shared by every executor) */
    int flags;     /* 1 OnInit pass, 4 OnDestroy pass, 8 abort the rule */
    void *mem;
} GearBox;

uint32_t eagl_gear_crc(const char *s);
/* Parses a .grs file (the data is copied). NULL if it is not a GEARS file. */
GearBox *eagl_gear_load(const uint8_t *d, uint32_t n, const char *file);
int eagl_gear_find(const GearBox *g, const char *name); /* object index by ObjectName, -1 */
void eagl_gear_free(GearBox *g);
void eagl_gear_level_free(void); /* the level's teardown: its state as at the start-up */
