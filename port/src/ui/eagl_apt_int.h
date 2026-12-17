/* EA Apt (the Flash-derived UI player of the original, linked into the game): the types the
 * runtime's two halves share. Original GERA code.
 *
 * The value model is the interpreter's own: its value objects carry a type in the low 6 bits of +4 (1 string,
 * 5 boolean, 6 float (32-bit), 7 integer (32-bit), 0x13 null, read as undefined by Equals2; >= 0xc objects) and the
 * handlers keep integers and floats apart (Add2 / Increment stay integer for two integers, Subtract / Multiply /
 * Divide are float, the truth test is "as an integer, non-zero"). GERA keeps the same split. */
#pragma once
#include <stdint.h>
#include <stddef.h>

typedef struct AptGc {
    struct AptGc *next;
    uint8_t kind, mark, perm;
} AptGc;
void *apt_perm_mark(void);         /* the permanent objects made so far */
void apt_perm_release(void *mark); /* those made since the mark freed */
enum { GK_STR = 1, GK_OBJ = 2 };

typedef struct AptStr {
    AptGc gc;
    uint32_t len, hash;
    char s[];
} AptStr;

enum { AV_UNDEF = 0, AV_STR = 1, AV_BOOL = 5, AV_FLOAT = 6, AV_INT = 7, AV_OBJ = 12 };
typedef struct AptObj AptObj;
typedef struct {
    uint8_t t;
    union {
        int32_t i;
        float f;
        AptStr *s;
        AptObj *o;
    };
} AptVal;

struct AptVM;
typedef AptVal (*AptNative)(struct AptVM *vm, AptObj *self, AptVal thisv, int argc, const AptVal *argv);

enum { OC_OBJECT, OC_ARRAY, OC_FUNC, OC_NATIVE, OC_CLIP, OC_TEXT, OC_EXTERN };
typedef struct {
    AptStr *k;
    AptVal v;
} AptProp;

struct AptMovie;
struct AptNode;
struct AptObj {
    AptGc gc;
    uint8_t cls;
    AptObj *proto;
    AptProp *props;
    int nprops, cprops;
    /* OC_ARRAY */
    AptVal *arr;
    int alen, acap;
    /* OC_FUNC: DefineFunction keeps the body, its parameters and the constant pool in force */
    const uint8_t *code;
    uint32_t codelen;
    AptStr **params;
    int nparams;
    struct AptMovie *mv;
    const AptVal *pool;
    int npool;
    AptObj *scope; /* the timeline the function was defined in (its clip's object) */
    /* OC_NATIVE */
    AptNative fn;
    /* OC_CLIP / OC_TEXT */
    struct AptNode *node;
};

/* ---------------------------------------------------------------- the movie data (.apt / .const / .o / .xsh) */
enum {
    CH_SHAPE = 1,
    CH_TEXT = 2,
    CH_FONT = 3,
    CH_BUTTON = 4,
    CH_SPRITE = 5,
    CH_SOUND = 6,
    CH_IMAGE = 7,
    CH_MORPH = 8,
    CH_MOVIE = 9,
    CH_STATICTEXT = 10,
    CH_NONE = 11,
    CH_VIDEO = 12
};
enum { FI_ACTION = 1, FI_LABEL = 2, FI_PLACE = 3, FI_REMOVE = 4, FI_BGCOLOR = 5, FI_INITACTION = 8 };

typedef struct {
    uint32_t flags;
    const uint8_t *code;
} AptClipEvent;
typedef struct {
    uint8_t type;
    /* FI_PLACE (SWF PlaceObject2 flags: 1 move, 2 character, 4 matrix, 8 colour, 0x10 ratio, 0x20 name, 0x40 clip
     * depth, 0x80 clip actions) */
    uint32_t flags;
    int32_t depth, ch;
    float m[6];
    uint32_t mul, add;
    float ratio;
    const char *name;
    int32_t clipdepth;
    AptClipEvent *ev;
    int nev;
    /* FI_ACTION / FI_INITACTION */
    const uint8_t *code;
    int sprite;
    /* FI_LABEL */
    const char *label;
} AptItem;
typedef struct {
    AptItem *items;
    int n;
} AptFrame;

/* a shape's triangle strips (the .o's __Model:::<id>, one per fill: GouraudApt = colour, TextureApt = texture x
 * colour through the bitmap matrix) */
typedef struct {
    /* vertices, the strip's order, dequantised */
    float *xy;
    int nv;
    /* the strip */
    uint16_t *idx;
    int ni;
    float col[4]; /* the fill colour */
    int tex;      /* the movie's texture slot, -1 none */
    float tm[6];  /* texel = tm x position (rows: u = tm0 x + tm2 y + tm4, v = tm1 x + tm3 y + tm5) */
} AptMesh;

typedef struct {
    uint8_t type;
    float bounds[4];
    /* CH_SHAPE */
    AptMesh *mesh;
    int nmesh;
    /* CH_SPRITE / CH_MOVIE */
    AptFrame *frames;
    int nframes;
    const char **labels;
    int *label_frame;
    int nlabels;
    /* CH_TEXT */
    int font, align;
    uint32_t color;
    float height;
    int readonly, multiline, wordwrap;
    const char *content, *var;
    /* CH_FONT */
    const char *font_name;
    /* CH_IMAGE */
    int image;
    /* an imported character (the movie's import table: {library, export name, id}): resolved on first use */
    const char *imp_lib, *imp_name;
    struct AptMovie *imp_mv;
    int imp_ch;
    int imp_tried;
} AptChar;

typedef struct {
    char name[16];
    int handle, w, h;
} AptTex;

typedef struct AptMovie {
    char name[64];            /* "scr/snPause.swf" as asked for */
    uint8_t *apt, *cst, *obj; /* the files, owned */
    uint32_t apt_size, cst_size;
    AptChar *chars;
    int nchars;
    int width, height, ms;
    /* the .const items as values (strings permanent) */
    AptVal *consts;
    int nconsts;
    AptTex *tex;
    int ntex;
    /* the bitmaps (decoded on first use) */
    uint8_t *xsh;
    uint32_t xsh_size;
} AptMovie;

/* ---------------------------------------------------------------- the display list */
enum { NK_CLIP, NK_SHAPE, NK_TEXT };
typedef struct AptNode {
    uint8_t kind;
    AptMovie *mv;           /* the movie the definition is in */
    int ch;                 /* character id in mv (-1 for a loaded movie's root) */
    int pch;                /* the id it was placed by (differs from ch for an imported character) */
    const AptItem *placed_by; /* the timeline's PlaceObject that made it (NULL: made by script) */
    struct AptMovie *ev_mv; /* the movie its clip events' code is in (the placing one) */
    const AptChar *def;
    struct AptNode *parent;
    /* sorted by depth */
    struct AptNode **kids;
    int nkids, ckids;
    int32_t depth;
    int32_t clipdepth; /* the placement's clip depth, -1 for none (>= 0: a mask, left out of the parent's bounds) */
    AptStr *name;
    float m[6];           /* a b c d tx ty: x' = a x + c y + tx, y' = b x + d y + ty */
    float mul[4], add[4]; /* the colour transform (0..1 scale, add in 0..1) */
    float ratio;
    /* _alpha in percent multiplies mul[3] */
    int visible, alpha_set;
    float alpha;
    int script_moved; /* a script set the transform: the timeline's moves no longer apply */
    /* (as the Flash player: a clip's _xscale / _yscale / _rotation are kept as set, not taken back out of the matrix,
     * so a scale of 0 or below keeps the clip's facing; xf_ok = 0 when the timeline or a reset writes the matrix) */
    int xf_ok;
    float xf_sx, xf_sy, xf_rot, xf_ky;
    int removed;
    unsigned born; /* the tick it was created in (it does not advance in that tick) */
    /* NK_CLIP */
    const AptFrame *frames;
    int nframes;
    int cur; /* the current frame, 0-based; -1 before the first */
    int playing;
    int loaded_root;  /* a movie loaded into this clip (its frames and characters are the movie's) */
    AptMovie *own_mv; /* the loaded movie, owned by this clip */
    const AptClipEvent *ev;
    int nev;
    int init_done, load_done;
    /* NK_TEXT */
    AptStr *text; /* the text field's own text (the variable's value when it has one) */
    AptObj *obj;  /* the script object (clips and text fields) */
} AptNode;

/* ---------------------------------------------------------------- the interpreter */
#define APT_STACK 1024
typedef struct AptVM {
    AptVal stack[APT_STACK];
    int sp;
    AptGc *heap;
    size_t bytes, last_gc;
    AptObj *global, *object_proto, *array_proto, *func_proto, *clip_proto, *text_proto, *string_proto, *ext;
    AptObj *key_obj, *math_obj;
    AptNode *level0;
    int key_code, key_ctrl; /* Key.getCode / EA's Key.getController */
    int depth;              /* call depth */
    AptStr *s_empty, *s_true, *s_false, *s_length, *s_prototype, *s_proto, *s_this, *s_text, *s_onEnterFrame;
    /* the frames' action queue (frame actions run after the display list advance, in order) */
    /* frame: a frame's actions */
    struct {
        AptNode *n;
        const uint8_t *code;
        AptMovie *mv;
        int frame, origin;
    } *q;
    int nq, cq, qcur;
    int serial; /* the top-level action block running (the frame actions a goto in it supersedes) */
} AptVM;

extern AptVM *g_apt_vm;

/* strings and values */
AptStr *apt_str(AptVM *vm, const char *s, size_t n);
AptStr *apt_strz(AptVM *vm, const char *s);
AptStr *apt_str_perm(const char *s);
static inline AptVal av_undef(void) {
    AptVal v;
    v.t = AV_UNDEF;
    v.o = 0;
    return v;
}
static inline AptVal av_int(int32_t i) {
    AptVal v;
    v.t = AV_INT;
    v.i = i;
    return v;
}
static inline AptVal av_float(float f) {
    AptVal v;
    v.t = AV_FLOAT;
    v.f = f;
    return v;
}
static inline AptVal av_bool(int b) {
    AptVal v;
    v.t = AV_BOOL;
    v.i = b ? 1 : 0;
    return v;
}
static inline AptVal av_strv(AptStr *s) {
    AptVal v;
    v.t = AV_STR;
    v.s = s;
    return v;
}
static inline AptVal av_obj(AptObj *o) {
    AptVal v;
    if (o) {
        v.t = AV_OBJ;
        v.o = o;
    } else {
        v.t = AV_UNDEF;
        v.o = 0;
    }
    return v;
}
int32_t apt_to_int(AptVal v);
float apt_to_float(AptVal v);
AptStr *apt_to_str(AptVM *vm, AptVal v);
int apt_truth(AptVal v);                 /* the If / BranchIfFalse test:!= 0 */

/* objects */
AptObj *apt_obj_new(AptVM *vm, int cls, AptObj *proto);
AptVal apt_get(AptVM *vm, AptVal o, AptStr *k);
void apt_set(AptVM *vm, AptVal o, AptStr *k, AptVal v);
AptProp *apt_own(AptObj *o, AptStr *k);
void apt_own_set(AptVM *vm, AptObj *o, AptStr *k, AptVal v);
AptObj *apt_native(AptVM *vm, AptNative fn);
/* o.name = a native function object for fn (the built-in classes' methods) */
void apt_define_native(AptVM *vm, AptObj *o, const char *name, AptNative fn);
void apt_arr_push(AptVM *vm, AptObj *a, AptVal v);

/* execution */
AptVal apt_call(AptVM *vm, AptVal fn, AptVal thisv, int argc, const AptVal *argv);
void apt_run(AptVM *vm, AptNode *target, AptMovie *mv, const uint8_t *code);
AptVal apt_getvar_path(AptVM *vm, AptNode *target, const char *path);
AptNode *apt_resolve_target(AptVM *vm, AptNode *from, const char *path);
void apt_gc(AptVM *vm, int force);
void apt_vm_init(AptVM *vm);
void apt_vm_free(AptVM *vm);

/* the display list side the interpreter calls (eagl_apt.c) */
AptObj *apt_node_obj(AptVM *vm, AptNode *n);
AptNode *apt_child_by_name(AptNode *clip, const AptStr *name);
int apt_clip_prop_get(AptVM *vm, AptNode *n, const AptStr *k, AptVal *out);
int apt_clip_prop_set(AptVM *vm, AptNode *n, const AptStr *k, AptVal v);
void apt_clip_goto(AptVM *vm, AptNode *n, int frame, int play);
int apt_clip_label(const AptNode *n, const char *label);
void apt_load_movie(AptVM *vm, AptNode *target, const char *url);
void apt_fscommand(AptVM *vm, const char *cmd, const char *arg);
void apt_trace(const char *s);
const char *apt_extern_get(const char *name, char *buf, int cap);
const char *apt_loadvars_get(const char *url, char *buf, int cap); /* LoadVars.load: "a=b&..." or NULL */
AptStr *apt_node_path(AptVM *vm, AptNode *n);
void apt_text_set(AptVM *vm, AptNode *n, AptVal v);
AptVal apt_text_get(AptVM *vm, AptNode *n);
void apt_mark_display(AptVM *vm);
