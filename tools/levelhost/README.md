# Level-cycle host harness

GERA built for x86 (32-bit, as the Vita) with AddressSanitizer and small shims for vitaGL, the Vita kernel / display /
input calls and the movie player (`host_gl.c`, `host_sce.c`, `host_movie.c`). It plays real levels from the player's own
data, switches levels in-process the way the game does, and after every level's teardown reports what that level left
behind (`host_track.c`):

- **heap**: every live block GERA allocated during the level (malloc / calloc / realloc / strdup are wrapped), by call site;
- **GL objects**: textures, buffers, programs, shaders, framebuffers, and vglAlloc blocks made during the level;
- **kernel objects**: threads (running, or ended but not deleted), semaphores, mutexes;
- **statics**: every writable static of GERA's sources (file and function scope, from the binary's symbol table) that
  differs from its value when the start-up finished.

`keep.txt` lists what is kept across levels on purpose (`file:symbol reason`, `file:name.` for a function's static,
`file:*`, `@function` for heap / GL call sites), as the original keeps SCoreGameSettings and its start-up state.

```bash
tools/levelhost/build.sh                      # -> /tmp/levelhost/gera_host (HOST_DATA: the data root holding DATA/, ending in /)
HOST_FRAMES=60 HOST_FE_NEXT=1_3 tools/levelhost/run.sh /tmp/out.txt -level 1/1_99
```

Each level plays `HOST_FRAMES` frames, then ends (level_end_next: the outro, the stats screen closed after 30 frames,
the carry-over, game.cfg's next level); the front end loads `HOST_FE_NEXT`. `HOST_RESTART_AT=N` restarts the level at
frame N (the death path), `HOST_QUIT=1` leaves each level by the pause menu's Quit. `HOST_CKJUMP_EVERY=N` asks the debug menu's
Jump to Checkpoint every N frames for the level's next save point; `HOST_CKJUMP_AT="f id[,f id...]"` asks it for save point
`id` at frame `f`. `HOST_WARP="f x y z[,f x y z...]"` warps the player there at frame `f` (as a WarpMovieArenaTrigger,
yaw 0), to walk it into triggers. `HOST_MSG="f name[,f name...]"` broadcasts a user message at frame `f`;
`HOST_NPC_KILL="f name[,f name...]"` kills the placed NPC of that name by direct damage at frame `f`. `HOST_STRICT=1` exits 3 on any
finding. `sym.py` turns the report's `@0x...` addresses into functions and lines (run.sh does it).

The game's log goes to `<data>/gera.log` as on the Vita. Movies are not played (no VP6 decoder on the host).
