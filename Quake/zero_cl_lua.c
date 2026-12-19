/*
Zero Engine -- Lua client context: HUD and presentation (GPL v2 or later)

SDK step 4. scripts/client/main.lua runs in its own sandbox (same rules as the
server context: no io/os/debug/load/bytecode, require only from
scripts/client/, instruction quota and memory cap). It cannot change the game:
it only reads what the server sent (net values, player stats) and draws.

Hooks of the returned table:
  game.init()                       context opened (map ready)
  game.net(key, value)              a value from the server script changed
  game.draw(width, height, time)    every frame, over the 3D view and status bar
  game.shutdown()

engine.*:
  log(...)  time()  map()  screen() -> w, h
  net(key) -> string or nil         stat(name) -> number
      (health armor ammo shells nails rockets cells weapon frags
       monsters totalmonsters secrets totalsecrets)
  text(x, y, str [, alt])           8x8 console font; alt = gold characters
  fill(x, y, w, h, palette_index [, alpha])

Coordinates are a virtual screen as wide as the status bar scale gives
(320 or more units wide), origin top-left.

Unlike the server, a broken client script only switches itself off (the game
goes on without the custom HUD); the reason is printed to the console.
*/

#include "quakedef.h"
#include "zero.h"
#include "zero_lua.h"

static cvar_t	z_lua_cl_quota = {"z_lua_cl_quota", "50000", CVAR_NONE};
static cvar_t	z_lua_cl_mem = {"z_lua_cl_mem", "4", CVAR_NONE};
extern cvar_t	scr_sbarscale;

static zlctx_t	zc;
static int	zc_game_ref = LUA_NOREF;
static int	zc_net_ref = LUA_NOREF;
static float	zc_w = 320, zc_h = 200;

/* values from the server, kept in C: they can arrive while the client is still
   connecting, before the script context exists */
#define ZC_NETKEYS	128
static struct { char key[25]; char val[129]; } zc_netc[ZC_NETKEYS];

/* ------------------------------------------------------------ engine.* */

static int C_log (lua_State *L)
{
	int i, n = lua_gettop (L);
	for (i = 1; i <= n; i++)
	{
		Con_Printf ("%s%s", i > 1 ? " " : "", luaL_tolstring (L, i, NULL));
		lua_pop (L, 1);
	}
	Con_Printf ("\n");
	return 0;
}

static int C_time (lua_State *L)
{
	lua_pushnumber (L, cl.time);
	return 1;
}

static int C_map (lua_State *L)
{
	lua_pushstring (L, cl.mapname);
	return 1;
}

static int C_screen (lua_State *L)
{
	lua_pushnumber (L, zc_w);
	lua_pushnumber (L, zc_h);
	return 2;
}

static int C_net (lua_State *L)
{
	luaL_checkstring (L, 1);
	lua_rawgeti (L, LUA_REGISTRYINDEX, zc_net_ref);
	lua_pushvalue (L, 1);
	lua_rawget (L, -2);
	return 1;
}

static int C_stat (lua_State *L)
{
	static const struct { const char *name; int stat; } stats[] = {
		{"health", STAT_HEALTH}, {"armor", STAT_ARMOR}, {"ammo", STAT_AMMO},
		{"shells", STAT_SHELLS}, {"nails", STAT_NAILS}, {"rockets", STAT_ROCKETS},
		{"cells", STAT_CELLS}, {"weapon", STAT_ACTIVEWEAPON}, {"frags", STAT_FRAGS},
		{"monsters", STAT_MONSTERS}, {"totalmonsters", STAT_TOTALMONSTERS},
		{"secrets", STAT_SECRETS}, {"totalsecrets", STAT_TOTALSECRETS},
		{NULL, 0}
	};
	const char *name = luaL_checkstring (L, 1);
	int i;
	for (i = 0; stats[i].name; i++)
		if (!strcmp (stats[i].name, name))
		{
			lua_pushinteger (L, cl.stats[stats[i].stat]);
			return 1;
		}
	return luaL_argerror (L, 1, "unknown stat");
}

static int C_text (lua_State *L)
{
	float		x = (float) luaL_checknumber (L, 1), y = (float) luaL_checknumber (L, 2);
	const char	*s = luaL_checkstring (L, 3);
	int		alt = lua_toboolean (L, 4) ? 128 : 0;
	for (; *s && x < zc_w; s++, x += 8)
		if (*s != ' ')
			Draw_Character ((int) x, (int) y, ((byte) *s) | alt);
	return 0;
}

static int C_fill (lua_State *L)
{
	Draw_Fill ((int) luaL_checknumber (L, 1), (int) luaL_checknumber (L, 2),
		(int) luaL_checknumber (L, 3), (int) luaL_checknumber (L, 4),
		(int) luaL_checkinteger (L, 5) & 255, (float) CLAMP (0.0, luaL_optnumber (L, 6, 1.0), 1.0));
	return 0;
}

static const luaL_Reg zc_funcs[] =
{
	{"log", C_log}, {"time", C_time}, {"map", C_map}, {"screen", C_screen},
	{"net", C_net}, {"stat", C_stat}, {"text", C_text}, {"fill", C_fill},
	{NULL, NULL}
};

/* ------------------------------------------------------------ calls */

static int ZC_Traceback (lua_State *L)
{
	luaL_traceback (L, L, lua_tostring (L, 1) ? lua_tostring (L, 1) : "error", 1);
	return 1;
}

static void ZC_Close (void)
{
	if (zc.L)
	{
		lua_close (zc.L);
		zc.L = NULL;
	}
}

static qboolean ZC_PCall (int nargs)
{
	lua_State	*L = zc.L;
	int		base = lua_gettop (L) - nargs, r;
	double		t0 = Sys_DoubleTime (), ms;
	lua_pushcfunction (L, ZC_Traceback);
	lua_insert (L, base);
	r = lua_pcall (L, nargs, 0, base);
	ms = (Sys_DoubleTime () - t0) * 1000.0;
	zc.callback_ms += ms;
	if (ms > zc.callback_ms_peak)
		zc.callback_ms_peak = ms;
	zc.calls++;
	if (r != LUA_OK || zc.stop_reason[0])
	{
		Con_Printf ("client script stopped: %s\n", zc.stop_reason[0] ? zc.stop_reason : lua_tostring (L, -1));
		if (zc.stop_reason[0] && lua_tostring (L, -1))
			Con_Printf ("%s\n", lua_tostring (L, -1));
		ZC_Close ();
		return false;
	}
	lua_settop (L, 0);
	return true;
}

static qboolean ZC_GetHook (const char *name)
{
	lua_State *L = zc.L;
	if (!L)
		return false;
	lua_rawgeti (L, LUA_REGISTRYINDEX, zc_game_ref);
	if (!lua_istable (L, -1) || lua_getfield (L, -1, name) != LUA_TFUNCTION)
	{
		lua_settop (L, 0);
		return false;
	}
	lua_remove (L, -2);
	return true;
}

static void ZC_ResetQuota (void)
{
	zc.ticks = 0;
	zc.tick_limit = (int) q_max (1.0f, z_lua_cl_quota.value / ZL_HOOKSTEP);
	zc.stop_reason[0] = 0;
}

static int ZC_LoadMain (lua_State *L)
{
	return ZeroLua_LoadScript (L, "scripts/client/main.lua");
}

static void ZC_NetToScript (const char *key, const char *val);

/* ------------------------------------------------------------ lifecycle (cl_main.c) */

void ZeroLuaCL_Open (void)
{
	lua_State	*L;
	unsigned int	pathid;
	byte		*probe;

	ZC_Close ();
	probe = COM_LoadMallocFile ("scripts/client/main.lua", &pathid);
	if (!probe)
		return;
	free (probe);
	memset (&zc, 0, sizeof (zc));
	L = ZeroLua_NewSandbox (&zc, (size_t) (CLAMP (1.0f, z_lua_cl_mem.value, 64.0f) * 1024 * 1024), zc_funcs, "client");
	if (!L)
		return;
	zc.L = L;
	ZC_ResetQuota ();
	zc.tick_limit *= 10;
	lua_newtable (L);
	zc_net_ref = luaL_ref (L, LUA_REGISTRYINDEX);

	lua_pushcfunction (L, ZC_Traceback);
	lua_pushcfunction (L, ZC_LoadMain);
	if (lua_pcall (L, 0, 1, 1) != LUA_OK || lua_pcall (L, 0, 1, 1) != LUA_OK)
	{
		Con_Printf ("client script stopped: %s\n", lua_tostring (L, -1));
		ZC_Close ();
		return;
	}
	if (!lua_istable (L, -1))
	{
		Con_Printf ("client script stopped: scripts/client/main.lua must return the game table\n");
		ZC_Close ();
		return;
	}
	zc_game_ref = luaL_ref (L, LUA_REGISTRYINDEX);
	lua_settop (L, 0);
	if (ZC_GetHook ("init"))
		ZC_PCall (0);
	{
		int i;
		for (i = 0; i < ZC_NETKEYS && zc.L; i++)
			if (zc_netc[i].key[0])
				ZC_NetToScript (zc_netc[i].key, zc_netc[i].val);
	}
}

void ZeroLuaCL_Close (void)
{
	memset (zc_netc, 0, sizeof (zc_netc));
	if (ZC_GetHook ("shutdown"))
	{
		ZC_ResetQuota ();
		ZC_PCall (0);
	}
	ZC_Close ();
}

/* z_lua_reload: edited client scripts, the server's values stay */
void ZeroLuaCL_Reload (void)
{
	if (cls.state != ca_connected || cls.signon != SIGNONS)
		return;
	if (ZC_GetHook ("shutdown"))
	{
		ZC_ResetQuota ();
		ZC_PCall (0);
	}
	ZeroLuaCL_Open ();
}

static void ZC_NetToScript (const char *key, const char *val)
{
	lua_State *L = zc.L;
	if (!L)
		return;
	lua_rawgeti (L, LUA_REGISTRYINDEX, zc_net_ref);
	lua_pushstring (L, key);
	lua_pushstring (L, val);
	lua_rawset (L, -3);
	lua_settop (L, 0);
	if (ZC_GetHook ("net"))
	{
		ZC_ResetQuota ();
		lua_pushstring (L, key);
		lua_pushstring (L, val);
		ZC_PCall (2);
	}
}

/* server: zlnet <key> <value> (stufftext, reliable) */
static void ZC_Net_f (void)
{
	int i, freei = -1;
	if (Cmd_Argc () < 3)
		return;
	for (i = 0; i < ZC_NETKEYS; i++)
	{
		if (!strcmp (zc_netc[i].key, Cmd_Argv (1)))
			break;
		if (!zc_netc[i].key[0] && freei < 0)
			freei = i;
	}
	if (i == ZC_NETKEYS)
		i = freei;
	if (i < 0)
		return;
	q_strlcpy (zc_netc[i].key, Cmd_Argv (1), sizeof (zc_netc[i].key));
	q_strlcpy (zc_netc[i].val, Cmd_Argv (2), sizeof (zc_netc[i].val));
	ZC_NetToScript (zc_netc[i].key, zc_netc[i].val);
}

/* gl_screen.c, after the status bar */
void ZeroLuaCL_Draw (void)
{
	float s;
	extern canvastype currentcanvas;
	if (!zc.L || cls.signon != SIGNONS || !ZC_GetHook ("draw"))
		return;
	s = CLAMP (1.0f, scr_sbarscale.value, (float) glwidth / 320.0f);
	zc_w = glwidth / s;
	zc_h = glheight / s;
	GL_SetCanvas (CANVAS_DEFAULT);
	glMatrixMode (GL_PROJECTION);
	glLoadIdentity ();
	glOrtho (0, zc_w, zc_h, 0, -99999, 99999);
	glViewport (glx, gly, glwidth, glheight);
	glMatrixMode (GL_MODELVIEW);
	glLoadIdentity ();
	currentcanvas = CANVAS_INVALID;	/* the next GL_SetCanvas rebuilds its matrices */

	ZC_ResetQuota ();
	lua_pushnumber (zc.L, zc_w);
	lua_pushnumber (zc.L, zc_h);
	lua_pushnumber (zc.L, cl.time);
	ZC_PCall (3);
}

static void ZC_Info_f (void)
{
	int i;
	for (i = 0; i < ZC_NETKEYS; i++)
		if (zc_netc[i].key[0])
			Con_Printf ("  net %s = %s\n", zc_netc[i].key, zc_netc[i].val);
	if (!zc.L)
	{
		Con_Printf ("Lua client context: off\n");
		return;
	}
	Con_Printf ("Lua client context: %u KiB (peak %u, limit %u), %d calls, %.3f ms total, worst %.3f ms\n",
		(unsigned) (zc.mem >> 10), (unsigned) (zc.mem_peak >> 10), (unsigned) (zc.mem_limit >> 10),
		zc.calls, zc.callback_ms, zc.callback_ms_peak);
}

void ZeroLuaCL_Init (void)
{
	Cvar_RegisterVariable (&z_lua_cl_quota);
	Cvar_RegisterVariable (&z_lua_cl_mem);
	Cmd_AddCommand ("zlnet", ZC_Net_f);
	Cmd_AddCommand ("z_lua_cl", ZC_Info_f);
}
