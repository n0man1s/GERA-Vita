/* The compiled Lua 5.0 chunks of the .aso graphs (ScriptOperator choices, blend expressions `luaBeastExpr`),
 * run by a small interpreter of the opcodes the game's 1,081 chunks use. Original GERA code. */
#pragma once
#include <stdint.h>

/* The host side: global variables the chunk reads that it did not set (blend variables such as TurnRight),
 * and the registered C functions (SetStateChoice, GetPlayerWeaponHand ...). */
typedef struct {
    void *u;
    /* a variable's value: returns 1 and sets *v, or 0 (the global is nil unless it names a function) */
    int (*var)(void *u, const char *name, double *v);
    /* 1 if `name` is a registered C function */
    int (*has_fn)(void *u, const char *name);
    /* call it: returns the number of results written to ret (at most 4) */
    int (*call)(void *u, const char *name, const double *args, int nargs, double *ret);
    /* optional: as call, with the string arguments (sargs[i] the string, NULL for a non-string); used when set
     * (RegisterMeleeAnim takes strings) */
    int (*call_s)(void *u, const char *name, const double *args, const char *const *sargs, int nargs, double *ret);
} EaglLuaHost;

/* Runs a chunk (main function). Returns 0, or < 0 for an unsupported chunk / opcode. */
int eagl_lua_run(const uint8_t *chunk, uint32_t size, const EaglLuaHost *h);
/* A blend expression: runs the chunk (which sets the global `luaBeastExpr` to a function), calls that
 * function and returns its number in *v. Returns 0 on success. */
int eagl_lua_expr(const uint8_t *chunk, uint32_t size, const EaglLuaHost *h, double *v);
