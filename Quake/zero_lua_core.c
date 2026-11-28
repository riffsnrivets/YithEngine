/* Zero Engine: Lua 5.4.7 core + safe standard libraries in one translation unit.
   Lua is MIT licensed (see lua54/LICENSE_LUA.txt). Left out on purpose: io, os,
   debug, package (loadlib), linit -- the sandbox opens only what it needs. */
/* fixed string-hash seed: pairs() over string keys runs in the same order on every
   run, which the behaviour trace (z_svtrace) needs. Stock Lua mixes in time and addresses. */
#define luai_makeseed(L)	0x5A45524Fu

#ifdef ZERO_OWN_STRTOD	/* 32-bit Windows: see zero_strtod.c */
#include <stdlib.h>
double Zero_strtod (const char *s, char **endptr);
#undef strtod
#define strtod Zero_strtod
#endif

#include "lua54/lapi.c"
#include "lua54/lcode.c"
#include "lua54/lctype.c"
#include "lua54/ldebug.c"
#include "lua54/ldo.c"
#include "lua54/ldump.c"
#include "lua54/lfunc.c"
#include "lua54/lgc.c"
#include "lua54/llex.c"
#include "lua54/lmem.c"
#include "lua54/lobject.c"
#include "lua54/lopcodes.c"
#include "lua54/lparser.c"
#include "lua54/lstate.c"
#include "lua54/lstring.c"
#include "lua54/ltable.c"
#include "lua54/ltm.c"
#include "lua54/lundump.c"
#include "lua54/lvm.c"
#include "lua54/lzio.c"
#include "lua54/lauxlib.c"
#include "lua54/lbaselib.c"
#include "lua54/lcorolib.c"
#include "lua54/lmathlib.c"
#include "lua54/lstrlib.c"
#include "lua54/ltablib.c"
#include "lua54/lutf8lib.c"
