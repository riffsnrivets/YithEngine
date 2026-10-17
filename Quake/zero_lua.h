/* Zero Engine -- shared Lua sandbox (server: zero_game_lua.c, client: zero_cl_lua.c) */
#ifndef ZERO_LUA_H
#define ZERO_LUA_H

#include "lua54/lua.h"
#include "lua54/lauxlib.h"

typedef struct
{
	lua_State	*L;
	size_t		mem, mem_peak, mem_limit;
	int		ticks;			/* count-hook calls this frame (1 per ZL_HOOKSTEP instructions) */
	int		tick_limit;
	char		stop_reason[96];	/* set when a limit broke */
	double		callback_ms, callback_ms_peak;
	int		calls;
} zlctx_t;

#define ZL_HOOKSTEP	1000

/* new sandboxed state: base/string/table/math/utf8/coroutine only, `engine` = funcs,
   require() limited to scripts/<dir>/, instruction hook + memory cap from c */
lua_State	*ZeroLua_NewSandbox (zlctx_t *c, size_t mem_limit, const luaL_Reg *funcs, const char *dir);
int		ZeroLua_LoadScript (lua_State *L, const char *path);	/* pushes the chunk or raises */

#endif
