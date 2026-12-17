#include "ai/eagl_gear.h"
#include "core/eagl_reset.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/bytes.h"
#include "core/eagl_bpd.h" /* eagl_crc32 */

#ifdef GERA_PROF
uint64_t eagl_gear_pfc[2]; /* (profile builds) per window: name CRCs computed, their characters */
#endif
uint32_t eagl_gear_crc(const char *s) {
#ifdef GERA_PROF
    eagl_gear_pfc[0]++;
    for (const char *t = s; *t; t++) eagl_gear_pfc[1]++;
#endif
    return eagl_crc32(s);
}

static const char *const PROP[GP_COUNT] = { "SquadName",
                                            "EncounterName",
                                            "TriggerName",
                                            "PlayerNum",
                                            "NumGuysInSquad",
                                            "PercentageLeft",
                                            "HealthPercentage",
                                            "ShieldPercentage",
                                            "TimerName",
                                            "TestTime",
                                            "TimeoutTime",
                                            "MessageToPost",
                                            "MessageID",
                                            "MessageGroup",
                                            "MessageText",
                                            "Source",
                                            "Dest",
                                            "Arg0",
                                            "Arg1",
                                            "Min",
                                            "Max",
                                            "RuleName",
                                            "Enable",
                                            "ExecutorOnly",
                                            "GearBoxName",
                                            "Operator",
                                            "IsAdvancing",
                                            "SoundName",
                                            "NodeGroup0Name",
                                            "NodeGroup1Name",
                                            "NodeGroup2Name",
                                            "NodeGroup3Name",
                                            "NodeGroup4Name",
                                            "NodeGroup5Name",
                                            "NodeGroup6Name",
                                            "NodeGroup7Name",
                                            "NodeGroup8Name",
                                            "NodeGroup9Name" };
#define MAXCH  8
#define MAXREF 64
/* field-name CRCs (the names the engine builds with sprintf: "%sNumChunks", "%s%dIsLiteral", "%s%dValue",
 * "Predicate%d", "Action%d", "Operand%d") */
static struct {
    int init;
    uint32_t objname, op, npred, nact, nopnd, dof, dofe, name;
    uint32_t pred[MAXREF], act[MAXREF], opnd[MAXREF];
    uint32_t nch[GP_COUNT], lit[GP_COUNT][MAXCH], val[GP_COUNT][MAXCH];
} K;
static void keys(void) {
    if (K.init) return;
    char b[64];
    K.objname = eagl_gear_crc("ObjectName");
    K.op = eagl_gear_crc("Operator");
    K.npred = eagl_gear_crc("NumPredicates");
    K.nact = eagl_gear_crc("NumActions");
    K.nopnd = eagl_gear_crc("NumOperands");
    K.dof = eagl_gear_crc("DisableOnFire");
    K.dofe = eagl_gear_crc("DisableOnlyForExecutor");
    K.name = eagl_gear_crc("Name");
    for (int k = 0; k < MAXREF; k++) {
        snprintf(b, sizeof(b), "Predicate%d", k);
        K.pred[k] = eagl_gear_crc(b);
        snprintf(b, sizeof(b), "Action%d", k);
        K.act[k] = eagl_gear_crc(b);
        snprintf(b, sizeof(b), "Operand%d", k);
        K.opnd[k] = eagl_gear_crc(b);
    }
    for (int p = 0; p < GP_COUNT; p++) {
        snprintf(b, sizeof(b), "%sNumChunks", PROP[p]);
        K.nch[p] = eagl_gear_crc(b);
        for (int k = 0; k < MAXCH; k++) {
            snprintf(b, sizeof(b), "%s%dIsLiteral", PROP[p], k);
            K.lit[p][k] = eagl_gear_crc(b);
            snprintf(b, sizeof(b), "%s%dValue", PROP[p], k);
            K.val[p][k] = eagl_gear_crc(b);
        }
    }
    K.init = 1;
}

static const struct {
    const char *n;
    int c;
} CLASSES[] = {
    { "CResult", GC_RESULT },
    { "CLogicOpAnd", GC_AND },
    { "CLogicOpOr", GC_OR },
    { "CLogicOpNot", GC_NOT },
    { "CLogicOpNor", GC_NOR },
    { "CLogicOpNand", GC_NAND },
    { "CConditionAlwaysTrue", GC_ALWAYS },
    { "CConditionOnInit", GC_ONINIT },
    { "CConditionOnDestroy", GC_ONDESTROY },
    { "CConditionOnMessage", GC_ONMSG },
    { "CConditionOnUserMessage", GC_ONUSERMSG },
    { "CConditionValueCompareInt", GC_CMPINT },
    { "CConditionTestNumInSquad", GC_NUMINSQUAD },
    { "CConditionTestSquadHealth", GC_SQUADHEALTH },
    { "CConditionTestSquadShields", GC_SQUADSHIELDS },
    { "CConditionTestEncounterHealth", GC_ENCHEALTH },
    { "CConditionTestTimerState", GC_TIMERSTATE },
    { "CConditionPlayerIsInTriggerVolume", GC_PLAYERINVOL },
    { "CConditionPlayerHasWeapon", GC_HASWEAPON },
    { "CSpawnSquadAction", GC_SPAWNSQUAD },
    { "CCreateEncounterAction", GC_CREATEENC },
    { "CDestroyEncounterAction", GC_DESTROYENC },
    { "CActionSetVariableInt", GC_SETINT },
    { "CActionSetVariableString", GC_SETSTR },
    { "CActionIntMath", GC_INTMATH },
    { "CActionGenerateRandomInt", GC_RANDINT },
    { "CActionEnableRule", GC_ENABLERULE },
    { "CCreateTimerAction", GC_CREATETIMER },
    { "CResetTimerAction", GC_RESETTIMER },
    { "CSendUserMessageAction", GC_SENDUSER },
    { "CSendMessageAction", GC_SENDMSG },
    { "CActionDisplayDebugMessage", GC_DEBUG },
    { "CAttackAndTakeNodeGroupsAction", GC_ATTACKTAKE },
    { "CReplaceNodeGroupsAction", GC_REPLACENG },
    { "CAddOrDeleteNodeSquadGroupAction", GC_ADDDELNG },
    { "CPlaySoundFromSquadAction", GC_PLAYSQ },
};

typedef struct {
    uint32_t type, crc, size;
    const uint8_t *p;
} Field;

int eagl_gear_find(const GearBox *g, const char *name) {
    for (int i = 0; i < g->no; i++)
        if (!strcmp(g->o[i].name, name)) return i;
    return -1;
}

static const GearBox *g_sort;
static int cmp_res(const void *a, const void *b) {
    return strcmp(g_sort->o[*(const int *)a].name, g_sort->o[*(const int *)b].name);
}
static const char *const *g_pname;
static int cmp_node(const void *a, const void *b) { /* by predicate name, then creation order */
    const GearNode *x = a, *y = b;
    int c = strcmp(g_pname[x->idx], g_pname[y->idx]);
    return c ? c : x->idx - y->idx;
}

GearBox *eagl_gear_load(const uint8_t *src, uint32_t n, const char *file) {
    keys();
    if (n < 12 || memcmp(src, "RAEG", 4)) return NULL;
    GearBox *g = calloc(1, sizeof(GearBox));
    uint8_t *d = malloc(n);
    if (!g || !d) {
        free(g);
        free(d);
        return NULL;
    }
    memcpy(d, src, n);
    g->mem = d;
    snprintf(g->file, sizeof(g->file), "%s", file);
    g->name = "";
    uint32_t nobj = rd32(d + 8), o = 12;
    g->o = calloc(nobj ? nobj : 1, sizeof(GearObj));
    Field *fl = malloc(4096 * sizeof(Field));
    for (uint32_t k = 0; k < nobj && o + 8 <= n; k++) {
        uint32_t nl = rd32(d + o), nf = rd32(d + o + 4);
        o += 8;
        if (o + nl > n) break;
        const char *cls = (const char *)d + o;
        o += nl;
        uint32_t m = 0;
        for (uint32_t j = 0; j < nf && o + 12 <= n; j++) {
            Field f = { rd32(d + o), rd32(d + o + 4), rd32(d + o + 8), d + o + 12 };
            o += 12 + f.size;
            if (o > n) break;
            if (m < 4096) fl[m++] = f;
        }
        if (!strcmp(cls, "GearboxInfo")) {
            for (uint32_t j = 0; j < m; j++)
                if (fl[j].crc == K.name && fl[j].type == GT_STRING) g->name = (const char *)fl[j].p;
            continue;
        }
        GearObj *ob = &g->o[g->no++];
        ob->clsname = cls;
        ob->name = "";
        ob->op = -1;
        ob->cls = GC_OTHER;
        for (size_t c = 0; c < sizeof(CLASSES) / sizeof(CLASSES[0]); c++)
            if (!strcmp(cls, CLASSES[c].n)) ob->cls = CLASSES[c].c;
        const char *refs[MAXREF] = { 0 }, *acts[MAXREF] = { 0 };
        int nref = 0, nact = 0;
        for (uint32_t j = 0; j < m; j++) {
            Field *f = &fl[j];
            int32_t iv = f->size >= 4 ? (int32_t)rd32(f->p) : 0;
            if (f->crc == K.objname)
                ob->name = (const char *)f->p;
            else if (f->crc == K.op && f->type == GT_STRING) {
                const char *s = (const char *)f->p;
                ob->op = !strcmp(s, "=")    ? 0
                         : !strcmp(s, "!=") ? 1
                         : !strcmp(s, "<")  ? 2
                         : !strcmp(s, "<=") ? 3
                         : !strcmp(s, ">")  ? 4
                         : !strcmp(s, ">=") ? 5
                                            : -1;
                ob->negate = strcmp(s, "INSIDE") != 0;
            } else if (f->crc == K.npred || f->crc == K.nopnd)
                nref = iv;
            else if (f->crc == K.nact)
                nact = iv;
            else if (f->crc == K.dof)
                ob->dof = iv;
            else if (f->crc == K.dofe)
                ob->dofe = iv;
            else
                for (int r = 0; r < MAXREF; r++) {
                    if (f->crc == K.pred[r] || f->crc == K.opnd[r]) refs[r] = (const char *)f->p;
                    if (f->crc == K.act[r]) acts[r] = (const char *)f->p;
                }
        }
        if (nref > MAXREF) nref = MAXREF;
        if (nact > MAXREF) nact = MAXREF;
        ob->nref = nref;
        ob->nact = nact;
        ob->ref = malloc((nref + 1) * sizeof(int));
        ob->act = malloc((nact + 1) * sizeof(int));
        ob->refn = malloc((nref + 1) * sizeof(char *));
        /* resolved below */
        for (int r = 0; r < nref; r++) {
            ob->refn[r] = refs[r] ? refs[r] : "";
            ob->ref[r] = refs[r] ? -2 - (int)(refs[r] - (const char *)d) : -1;
        }
        for (int r = 0; r < nact; r++) ob->act[r] = acts[r] ? -2 - (int)(acts[r] - (const char *)d) : -1;
        for (int p = 0; p < GP_COUNT; p++) { /* argument expressions */
            int nc = -1;
            for (uint32_t j = 0; j < m; j++)
                if (fl[j].crc == K.nch[p]) nc = (int)rd32(fl[j].p);
            if (nc <= 0) continue;
            if (nc > MAXCH) nc = MAXCH;
            GearChunk *ch = calloc(nc, sizeof(GearChunk));
            for (int c = 0; c < nc; c++) {
                ch[c].lit = 1;
                ch[c].s = "";
                for (uint32_t j = 0; j < m; j++) {
                    Field *f = &fl[j];
                    if (f->crc == K.lit[p][c]) ch[c].lit = rd32(f->p) != 0;
                    if (f->crc == K.val[p][c]) {
                        ch[c].type = (uint8_t)f->type;
                        if (f->type == GT_STRING)
                            ch[c].s = (const char *)f->p;
                        else if (f->type == GT_FLOAT) {
                            memcpy(&ch[c].f, f->p, 4);
                            ch[c].i = (int32_t)ch[c].f;
                        } else {
                            ch[c].i = (int32_t)rd32(f->p);
                            ch[c].f = (float)ch[c].i;
                        }
                    }
                }
            }
            ob->arg[p].c = ch;
            ob->arg[p].n = nc;
        }
        if (ob->cls == GC_ONMSG || ob->cls == GC_ONUSERMSG) {
            const GearArg *a = &ob->arg[GP_MSGID];
            if (a->n) {
                const GearChunk *c = &a->c[a->n - 1];
                ob->msgid = ob->cls == GC_ONUSERMSG ? (c->type == GT_STRING ? eagl_gear_crc(c->s) : 0) : (uint32_t)c->i;
            }
        }
    }
    free(fl);
    /* references by name */
    for (int i = 0; i < g->no; i++) {
        GearObj *ob = &g->o[i];
        for (int r = 0; r < ob->nref; r++)
            if (ob->ref[r] <= -2) ob->ref[r] = eagl_gear_find(g, (const char *)d + (-2 - ob->ref[r]));
        for (int r = 0; r < ob->nact; r++)
            if (ob->act[r] <= -2) ob->act[r] = eagl_gear_find(g, (const char *)d + (-2 - ob->act[r]));
    }
    /* the rule table: results in name order, one node per predicate, grouped by predicate name */
    int *res = malloc((g->no + 1) * sizeof(int)), nres = 0, nn = 0;
    for (int i = 0; i < g->no; i++)
        if (g->o[i].cls == GC_RESULT) {
            res[nres++] = i;
            nn += g->o[i].nref;
        }
    g_sort = g;
    qsort(res, nres, sizeof(int), cmp_res);
    g->node = calloc(nn + 1, sizeof(GearNode));
    const char **pname = malloc((nn + 1) * sizeof(char *));
    for (int r = 0; r < nres; r++) {
        GearObj *ob = &g->o[res[r]];
        for (int k = 0; k < ob->nref; k++) {
            GearNode *nd = &g->node[g->nnode];
            nd->pred = ob->ref[k];
            nd->res = res[r];
            nd->idx = g->nnode;
            nd->pname = ob->refn[k];
            pname[g->nnode] = ob->refn[k];
            g->nnode++;
        }
    }
    g_pname = pname;
    qsort(g->node, g->nnode, sizeof(GearNode), cmp_node);
    g->group = calloc(g->nnode + 1, sizeof(GearGroup));
    for (int k = 0; k < g->nnode; k++) {
        if (!g->ngroup || strcmp(pname[g->node[k].idx], pname[g->node[g->group[g->ngroup - 1].first].idx])) {
            g->group[g->ngroup].pred = g->node[k].pred;
            g->group[g->ngroup].first = k;
            g->group[g->ngroup].name = pname[g->node[k].idx];
            g->ngroup++;
        }
        g->group[g->ngroup - 1].n++;
    }
    free(pname);
    free(res);
    g->bits = malloc(g->nnode + 1);
    memset(g->bits, 1, g->nnode + 1);
    return g;
}

void eagl_gear_free(GearBox *g) {
    if (!g) return;
    for (int i = 0; i < g->no; i++) {
        free(g->o[i].ref);
        free(g->o[i].act);
        free(g->o[i].refn);
        for (int p = 0; p < GP_COUNT; p++) free((void *)g->o[i].arg[p].c);
    }
    free(g->o);
    free(g->node);
    free(g->group);
    free(g->bits);
    free(g->mem);
    free(g);
}

/* the level's teardown: the GEARS rules' sort context; every static of the level's as at the process start
 * (eagl_reset.h) */
#define EAGL_GEAR_LEVEL_FREE_INIT(X) X(g_pname) X(g_sort)
#define EAGL_GEAR_LEVEL_FREE_ZERO(X)
LEVEL_STATE(EAGL_GEAR_LEVEL_FREE_INIT, EAGL_GEAR_LEVEL_FREE_ZERO)
void eagl_gear_level_free(void) {
    level_state_reset();
}
