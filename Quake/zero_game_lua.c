/*
Zero Engine -- Lua 5.4 server game context (GPL v2 or later; Lua itself is MIT)

SDK step 3. The QuakeC game keeps running; a sandboxed Lua context sits next to
it and owns the entities it spawns (or claims from the map). Every entity has
exactly one owner: events for Lua-owned entities go to Lua, all others to QC.

Scripts: <game>/scripts/server/main.lua (+ require("name") for
scripts/server/name.lua). Only text chunks, no bytecode. No io, os, debug,
package, load, dofile; print goes to the console; math.random uses the
engine's recordable game stream, so z_svtrace stays deterministic.

Limits (design: stop, never continue silently on the authoritative server):
  z_lua_quota    instructions per server frame (default 100000)
  z_lua_mem      MiB per context (default 8)
A script error or a broken limit stops the Lua context and ends the map with
an error message.

Script interface (all ids are integers; vectors are {x, y, z}):
  game.map_start(mapname)        after QC spawned the map; precache allowed here
  game.tick(time, dt)            every server frame, after QC StartFrame
  game.player_join(player)       after QC PutClientInServer
  game.player_leave(player)
  game.map_end()
  game.classes[classname](id)    claim map entities QC has no spawn function for

  engine.log(...)                     engine.time()
  engine.random()                     engine.players() -> {ids}
  engine.precache_model(name)         engine.precache_sound(name)
  engine.spawn(classname) -> id       engine.remove(id)
  engine.get(id) -> table             engine.set(id, table)       (owned only)
  engine.setmodel(id, name)           engine.setsize(id, mins, maxs)
  engine.think(id, delay, fn)         engine.on(id, "touch"|"blocked", fn)
  engine.sound(id, chan, name, vol, attn)
  engine.centerprint(player, text)
  engine.trace(start, end, ignore) -> {fraction, endpos, normal, ent}
  engine.find(classname [, after]) -> id or nil
  engine.owned(id) -> bool
*/

#include "quakedef.h"
#include "zero.h"
#include "zero_skel.h"
#include "zero_gameapi.h"
#include "lua54/lua.h"
#include "lua54/lauxlib.h"
#include "lua54/lualib.h"

static cvar_t	z_lua_quota = {"z_lua_quota", "100000", CVAR_NONE};
static cvar_t	z_lua_mem = {"z_lua_mem", "8", CVAR_NONE};

static const zengineapi_t	*zl_api;	/* EngineAPI handed over in the query */
static zgameapi_t		zl_qc;		/* the QuakeC backend underneath */
static zctx_t			*zl_ctx;

#include "zero_lua.h"

static zlctx_t	zl;			/* the server context */
static zentity_t zl_owned[MAX_EDICTS];	/* id this slot had when Lua took it */
static int	zl_handlers_ref = LUA_NOREF;	/* registry: ents[id] = {think=, touch=, blocked=} */
static int	zl_game_ref = LUA_NOREF;	/* registry: the game table */

/* ------------------------------------------------------------ limits */

static void *ZL_Alloc (void *ud, void *ptr, size_t osize, size_t nsize)
{
	zlctx_t *c = (zlctx_t *) ud;
	size_t old = ptr ? osize : 0;
	if (nsize == 0)
	{
		free (ptr);
		c->mem -= old;
		return NULL;
	}
	if (nsize > old && c->mem + (nsize - old) > c->mem_limit)
	{
		if (!c->stop_reason[0])
			q_snprintf (c->stop_reason, sizeof (c->stop_reason), "memory limit %u KiB", (unsigned) (c->mem_limit >> 10));
		return NULL;	/* Lua raises a memory error */
	}
	ptr = realloc (ptr, nsize);
	if (ptr)
	{
		c->mem = c->mem - old + nsize;
		if (c->mem > c->mem_peak)
			c->mem_peak = c->mem;
	}
	return ptr;
}

static zlctx_t *ZL_Ctx (lua_State *L)
{
	void *ud;
	lua_getallocf (L, &ud);
	return (zlctx_t *) ud;
}

static void ZL_Hook (lua_State *L, lua_Debug *ar)
{
	zlctx_t *c = ZL_Ctx (L);
	(void) ar;
	if (++c->ticks > c->tick_limit)
	{
		/* a caught error does not refill the budget: every further step fails too */
		if (!c->stop_reason[0])
			q_snprintf (c->stop_reason, sizeof (c->stop_reason), "instruction quota %d exceeded", c->tick_limit * ZL_HOOKSTEP);
		luaL_error (L, "instruction quota exceeded");
	}
}

void ZeroLua_ResetQuota (void)
{
	zl.ticks = 0;
	zl.tick_limit = (int) q_max (1.0f, z_lua_quota.value / ZL_HOOKSTEP);
}

/* ------------------------------------------------------------ helpers */

static int ZL_Owned (zentity_t id)
{
	uint32_t n = (uint32_t) id;
	return n && n <= MAX_EDICTS && zl_owned[n - 1] == id && Zero_EntFromId (id);
}

/* 0-based client slot, or -1 */
static int ZL_PlayerSlot (edict_t *e)
{
	int n = NUM_FOR_EDICT (e) - 1;
	return (n >= 0 && n < svs.maxclients && n < MAX_SCOREBOARD) ? n : -1;
}

static zentity_t ZL_CheckId (lua_State *L, int idx)
{
	return (zentity_t) luaL_checkinteger (L, idx);
}

static zentity_t ZL_CheckOwned (lua_State *L, int idx)
{
	zentity_t id = ZL_CheckId (L, idx);
	if (!ZL_Owned (id))
		luaL_error (L, "entity %I is not owned by this script (the base game owns it, or it was removed)", (lua_Integer) id);
	return id;
}

static void ZL_CheckResult (lua_State *L, zresult_t r, const char *what)
{
	static const char *names[] = {"ok", "invalid", "denied", "limit", "unsupported"};
	if (r != ZR_OK)
		luaL_error (L, "%s: %s", what, (unsigned) r < 5 ? names[r] : "?");
}

static void ZL_PushVec (lua_State *L, const float *v)
{
	lua_createtable (L, 0, 3);
	lua_pushnumber (L, v[0]); lua_setfield (L, -2, "x");
	lua_pushnumber (L, v[1]); lua_setfield (L, -2, "y");
	lua_pushnumber (L, v[2]); lua_setfield (L, -2, "z");
}

static void ZL_CheckVec (lua_State *L, int idx, float *out)
{
	static const char *k[3] = {"x", "y", "z"};
	int i;
	idx = lua_absindex (L, idx);
	luaL_checktype (L, idx, LUA_TTABLE);
	for (i = 0; i < 3; i++)
	{
		if (lua_getfield (L, idx, k[i]) == LUA_TNIL)
		{
			lua_pop (L, 1);
			lua_geti (L, idx, i + 1);
		}
		out[i] = (float) luaL_checknumber (L, -1);
		lua_pop (L, 1);
	}
}

/* ------------------------------------------------------------ engine.* */

static int L_log (lua_State *L)
{
	int i, n = lua_gettop (L);
	luaL_Buffer b;
	luaL_buffinit (L, &b);
	for (i = 1; i <= n; i++)
	{
		if (i > 1)
			luaL_addchar (&b, ' ');
		luaL_tolstring (L, i, NULL);
		luaL_addvalue (&b);
	}
	luaL_addchar (&b, '\n');
	luaL_pushresult (&b);
	Con_Printf ("%s", lua_tostring (L, -1));
	return 0;
}

static int L_time (lua_State *L)
{
	double t;
	zl_api->Time (zl_ctx, &t);
	lua_pushnumber (L, t);
	return 1;
}

/* scripts draw from the context's own stream 0: seeded per map, saved with
   the game, fixed while a behaviour trace records */
static double ZL_Rand01 (void)
{
	uint32_t r = 0;
	zl_api->Random (zl_ctx, 0, &r);
	return (r >> 8) * (1.0 / 16777216.0);	/* [0, 1) */
}

static int L_random (lua_State *L)
{
	lua_pushnumber (L, ZL_Rand01 ());
	return 1;
}

/* math.random replacement on the same stream: random(), random(m), random(m, n) */
static int L_mathrandom (lua_State *L)
{
	lua_Integer lo, hi;
	double r = ZL_Rand01 ();
	switch (lua_gettop (L))
	{
	case 0:
		lua_pushnumber (L, r);
		return 1;
	case 1:
		lo = 1;
		hi = luaL_checkinteger (L, 1);
		break;
	default:
		lo = luaL_checkinteger (L, 1);
		hi = luaL_checkinteger (L, 2);
		break;
	}
	luaL_argcheck (L, lo <= hi, 1, "interval is empty");
	lua_pushinteger (L, lo + (lua_Integer) (r * (double) (hi - lo + 1)));
	return 1;
}

static int L_players (lua_State *L)
{
	zentity_t	ids[MAX_SCOREBOARD];
	uint32_t	n, i;
	zl_api->ListPlayers (zl_ctx, ids, MAX_SCOREBOARD, &n);
	lua_createtable (L, (int) n, 0);
	for (i = 0; i < n && i < MAX_SCOREBOARD; i++)
	{
		lua_pushinteger (L, (lua_Integer) ids[i]);
		lua_rawseti (L, -2, i + 1);
	}
	return 1;
}

static int L_precache_model (lua_State *L)
{
	ZL_CheckResult (L, zl_api->Precache (zl_ctx, ZPRE_MODEL, luaL_checkstring (L, 1)), "precache_model (only in map_start or class spawn)");
	return 0;
}

static int L_precache_sound (lua_State *L)
{
	ZL_CheckResult (L, zl_api->Precache (zl_ctx, ZPRE_SOUND, luaL_checkstring (L, 1)), "precache_sound (only in map_start or class spawn)");
	return 0;
}

static void ZL_Own (zentity_t id)
{
	zl_owned[(uint32_t) id - 1] = id;
}

static int L_spawn (lua_State *L)
{
	zentity_t id;
	const char *cls = luaL_checkstring (L, 1);
	ZL_CheckResult (L, zl_api->Spawn (zl_ctx, &id), "spawn");
	ZL_Own (id);
	ZL_CheckResult (L, zl_api->WriteString (zl_ctx, id, ZSTR_CLASSNAME, cls), "spawn classname");
	lua_pushinteger (L, (lua_Integer) id);
	return 1;
}

static void ZL_ClearHandlers (lua_State *L, zentity_t id)
{
	lua_rawgeti (L, LUA_REGISTRYINDEX, zl_handlers_ref);
	lua_pushnil (L);
	lua_rawseti (L, -2, (lua_Integer) id);
	lua_pop (L, 1);
}

static int L_remove (lua_State *L)
{
	zentity_t id = ZL_CheckOwned (L, 1);
	ZL_ClearHandlers (L, id);
	ZL_CheckResult (L, zl_api->Destroy (zl_ctx, id), "remove");
	zl_owned[(uint32_t) id - 1] = 0;
	return 0;
}

static int L_owned (lua_State *L)
{
	lua_pushboolean (L, ZL_Owned ((zentity_t) luaL_checkinteger (L, 1)));
	return 1;
}

static int L_get (lua_State *L)
{
	zentity_t	id = ZL_CheckId (L, 1);
	zentitystate_t	st;
	char		buf[256];
	static const char *strnames[ZSTR_NUM] = {"classname", "targetname", "target", "model", "netname", "message"};
	int		i;

	if (zl_api->ReadEntity (zl_ctx, id, &st) != ZR_OK)
	{
		lua_pushnil (L);
		return 1;
	}
	lua_createtable (L, 0, 20);
	lua_pushinteger (L, (lua_Integer) id); lua_setfield (L, -2, "id");
	ZL_PushVec (L, st.origin); lua_setfield (L, -2, "origin");
	ZL_PushVec (L, st.angles); lua_setfield (L, -2, "angles");
	ZL_PushVec (L, st.velocity); lua_setfield (L, -2, "velocity");
	ZL_PushVec (L, st.mins); lua_setfield (L, -2, "mins");
	ZL_PushVec (L, st.maxs); lua_setfield (L, -2, "maxs");
	lua_pushnumber (L, st.health); lua_setfield (L, -2, "health");
	lua_pushnumber (L, st.frame); lua_setfield (L, -2, "frame");
	lua_pushnumber (L, st.skin); lua_setfield (L, -2, "skin");
	lua_pushnumber (L, st.effects); lua_setfield (L, -2, "effects");
	lua_pushinteger (L, st.solid); lua_setfield (L, -2, "solid");
	lua_pushinteger (L, st.movetype); lua_setfield (L, -2, "movetype");
	lua_pushinteger (L, st.flags); lua_setfield (L, -2, "flags");
	for (i = 0; i < ZSTR_NUM; i++)
		if (zl_api->ReadString (zl_ctx, id, i, buf, sizeof (buf)) != ZR_INVALID)
		{
			lua_pushstring (L, buf);
			lua_setfield (L, -2, strnames[i]);
		}
	if (ZL_PlayerSlot (Zero_EntFromId (id)) >= 0)
	{
		edict_t *e = Zero_EntFromId (id);
		lua_pushnumber (L, e->v.armorvalue); lua_setfield (L, -2, "armor");
		lua_pushnumber (L, e->v.armortype); lua_setfield (L, -2, "armor_type");
	}
	return 1;
}

static int ZL_OptNum (lua_State *L, int t, const char *k, float *out)
{
	int set = 0;
	if (lua_getfield (L, t, k) != LUA_TNIL)
	{
		*out = (float) luaL_checknumber (L, -1);
		set = 1;
	}
	lua_pop (L, 1);
	return set;
}

static void ZL_OptVec (lua_State *L, int t, const char *k, float *out)
{
	if (lua_getfield (L, t, k) != LUA_TNIL)
		ZL_CheckVec (L, -1, out);
	lua_pop (L, 1);
}

static int L_set (lua_State *L)
{
	zentity_t	id = ZL_CheckOwned (L, 1);
	zentitystate_t	st;
	float		f;
	luaL_checktype (L, 2, LUA_TTABLE);
	ZL_CheckResult (L, zl_api->ReadEntity (zl_ctx, id, &st), "set");
	ZL_OptVec (L, 2, "origin", st.origin);
	ZL_OptVec (L, 2, "angles", st.angles);
	ZL_OptVec (L, 2, "velocity", st.velocity);
	ZL_OptNum (L, 2, "health", &st.health);
	ZL_OptNum (L, 2, "frame", &st.frame);
	ZL_OptNum (L, 2, "skin", &st.skin);
	ZL_OptNum (L, 2, "effects", &st.effects);
	if (ZL_OptNum (L, 2, "solid", &f)) st.solid = (int32_t) f;
	if (ZL_OptNum (L, 2, "movetype", &f)) st.movetype = (int32_t) f;
	if (ZL_OptNum (L, 2, "flags", &f)) st.flags = (int32_t) f;
	ZL_CheckResult (L, zl_api->WriteEntity (zl_ctx, id, &st), "set");
	if (lua_getfield (L, 2, "targetname") == LUA_TSTRING)
		ZL_CheckResult (L, zl_api->WriteString (zl_ctx, id, ZSTR_TARGETNAME, lua_tostring (L, -1)), "set targetname");
	lua_pop (L, 1);
	if (lua_getfield (L, 2, "target") == LUA_TSTRING)
		ZL_CheckResult (L, zl_api->WriteString (zl_ctx, id, ZSTR_TARGET, lua_tostring (L, -1)), "set target");
	lua_pop (L, 1);
	return 0;
}

static float ZL_PlayerNum (lua_State *L, const char *what, float v, float lo, float hi)
{
	if (!(v >= lo && v <= hi))	/* NaN fails too */
		luaL_error (L, "player_set: %s must be %d..%d", what, (int) lo, (int) hi);
	return v;
}

/* engine.player_set(player, {health, armor, armor_type, origin, angles, velocity}) -> bool.
   Players stay QuakeC's: this writes only what a game rule needs. Everything is checked before
   anything is written. false = the new origin is inside something solid; nothing was changed.
   Killing goes through engine.damage, which runs the game's death rules. */
static int L_player_set (lua_State *L)
{
	edict_t		*e = Zero_EntFromId (ZL_CheckId (L, 1));
	float		health, armor, type;
	vec3_t		org, ang, vel;
	int		moved, turned, i;

	if (!e || e->free || ZL_PlayerSlot (e) < 0)
		return luaL_error (L, "player_set: not a player");
	if (e->v.health <= 0 || e->v.deadflag)
		return luaL_error (L, "player_set: the player is dead");
	luaL_checktype (L, 2, LUA_TTABLE);
	health = e->v.health;
	armor = e->v.armorvalue;
	type = e->v.armortype;
	VectorCopy (e->v.origin, org);
	VectorCopy (e->v.angles, ang);
	VectorCopy (e->v.velocity, vel);
	if (ZL_OptNum (L, 2, "health", &health))
		ZL_PlayerNum (L, "health", health, 1, 999);
	if (ZL_OptNum (L, 2, "armor", &armor))
		ZL_PlayerNum (L, "armor", armor, 0, 999);
	if (ZL_OptNum (L, 2, "armor_type", &type))
		ZL_PlayerNum (L, "armor_type", type, 0, 1);
	moved = lua_getfield (L, 2, "origin") != LUA_TNIL;
	turned = lua_getfield (L, 2, "angles") != LUA_TNIL;
	lua_pop (L, 2);
	ZL_OptVec (L, 2, "origin", org);
	ZL_OptVec (L, 2, "angles", ang);
	ZL_OptVec (L, 2, "velocity", vel);
	for (i = 0; i < 3; i++)
		if (!isfinite (org[i]) || !isfinite (ang[i]) || !isfinite (vel[i]))
			return luaL_error (L, "player_set: vectors must be finite");
	if (moved && SV_Move (org, e->v.mins, e->v.maxs, org, MOVE_NORMAL, e).startsolid)
	{
		lua_pushboolean (L, 0);
		return 1;
	}

	e->v.health = health;
	if (armor <= 0)
		type = 0;
	else if (type <= 0)
		type = 0.3f;	/* armour that absorbs nothing would be a trap: the weakest kind */
	e->v.armorvalue = armor;
	e->v.armortype = type;
	/* the status bar's armour icon */
	e->v.items = ((int) e->v.items & ~(IT_ARMOR1 | IT_ARMOR2 | IT_ARMOR3))
		| (type <= 0 ? 0 : type < 0.45f ? IT_ARMOR1 : type < 0.7f ? IT_ARMOR2 : IT_ARMOR3);
	VectorCopy (vel, e->v.velocity);
	if (turned)
	{
		VectorCopy (ang, e->v.angles);
		e->v.fixangle = 1;
	}
	if (moved)
	{
		VectorCopy (org, e->v.origin);
		e->v.flags = (int) e->v.flags & ~FL_ONGROUND;
		SV_LinkEdict (e, false);
	}
	lua_pushboolean (L, 1);
	return 1;
}

static int L_setmodel (lua_State *L)
{
	zentity_t id = ZL_CheckOwned (L, 1);
	ZL_CheckResult (L, zl_api->SetModel (zl_ctx, id, luaL_checkstring (L, 2)), "setmodel (precached?)");
	return 0;
}

static int L_setsize (lua_State *L)
{
	zentity_t id = ZL_CheckOwned (L, 1);
	float mins[3], maxs[3];
	ZL_CheckVec (L, 2, mins);
	ZL_CheckVec (L, 3, maxs);
	ZL_CheckResult (L, zl_api->SetSize (zl_ctx, id, mins, maxs), "setsize");
	return 0;
}

static void ZL_SetHandler (lua_State *L, zentity_t id, const char *kind, int fnidx)
{
	lua_rawgeti (L, LUA_REGISTRYINDEX, zl_handlers_ref);
	if (lua_rawgeti (L, -1, (lua_Integer) id) != LUA_TTABLE)
	{
		lua_pop (L, 1);
		lua_newtable (L);
		lua_pushvalue (L, -1);
		lua_rawseti (L, -3, (lua_Integer) id);
	}
	lua_pushvalue (L, fnidx);
	lua_setfield (L, -2, kind);
	lua_pop (L, 2);
}

static int ZL_HasHandler (lua_State *L, zentity_t id, const char *kind)
{
	int has = 0;
	lua_rawgeti (L, LUA_REGISTRYINDEX, zl_handlers_ref);
	if (lua_rawgeti (L, -1, (lua_Integer) id) == LUA_TTABLE)
	{
		has = lua_getfield (L, -1, kind) == LUA_TFUNCTION;
		lua_pop (L, 1);
	}
	lua_pop (L, 2);
	return has;
}

static int L_think (lua_State *L)
{
	zentity_t	id = ZL_CheckOwned (L, 1);
	double		delay = luaL_checknumber (L, 2), now;
	luaL_checktype (L, 3, LUA_TFUNCTION);
	zl_api->Time (zl_ctx, &now);
	ZL_SetHandler (L, id, "think", 3);
	ZL_CheckResult (L, zl_api->Schedule (zl_ctx, id, now + (delay > 0.001 ? delay : 0.001)), "think");
	return 0;
}

static int L_on (lua_State *L)
{
	zentity_t	id = ZL_CheckOwned (L, 1);
	const char	*kind = luaL_checkstring (L, 2);
	uint32_t	flags;
	if (strcmp (kind, "touch") && strcmp (kind, "blocked") && strcmp (kind, "damage") && strcmp (kind, "die") && strcmp (kind, "use"))
		luaL_argerror (L, 2, "\"touch\", \"blocked\", \"damage\", \"die\" or \"use\"");
	if (!lua_isnil (L, 3))
		luaL_checktype (L, 3, LUA_TFUNCTION);
	ZL_SetHandler (L, id, kind, 3);
	flags = (ZL_HasHandler (L, id, "touch") ? ZH_TOUCH : 0) | (ZL_HasHandler (L, id, "blocked") ? ZH_BLOCKED : 0);
	ZL_CheckResult (L, zl_api->SetHandlers (zl_ctx, id, flags), "on");
	if (!strcmp (kind, "use"))
	{
		edict_t *e = Zero_EntFromId (id);
		e->v.use = lua_isnil (L, 3) ? 0 : ZQC_MARK_BASE + ZQC_MARK_USE;
	}
	return 0;
}

static int L_sound (lua_State *L)
{
	zentity_t id = ZL_CheckId (L, 1);
	ZL_CheckResult (L, zl_api->Sound (zl_ctx, id, (int32_t) luaL_optinteger (L, 2, 0), luaL_checkstring (L, 3),
		(float) luaL_optnumber (L, 4, 1.0), (float) luaL_optnumber (L, 5, 1.0)), "sound (precached?)");
	return 0;
}

/* engine.sound_at({x,y,z}, name [, volume [, attenuation]]): from a point in the world, e.g. a keypad on a wall.
   Never play such sounds from a nearby character: speech-driven mouths would move with them. */
static int L_sound_at (lua_State *L)
{
	float org[3];
	ZL_CheckVec (L, 1, org);
	ZL_CheckResult (L, zl_api->SoundAt (zl_ctx, org, luaL_checkstring (L, 2),
		(float) luaL_optnumber (L, 3, 1.0), (float) luaL_optnumber (L, 4, 1.0)), "sound_at (precached?)");
	return 0;
}

static int L_centerprint (lua_State *L)
{
	ZL_CheckResult (L, zl_api->CenterPrint (zl_ctx, ZL_CheckId (L, 1), luaL_checkstring (L, 2)), "centerprint");
	return 0;
}

static int L_trace (lua_State *L)
{
	ztracequery_t	q;
	zhit_t		hit;
	memset (&q, 0, sizeof (q));
	ZL_CheckVec (L, 1, q.start);
	ZL_CheckVec (L, 2, q.end);
	q.ignore = (zentity_t) luaL_optinteger (L, 3, 0);
	q.type = (int32_t) luaL_optinteger (L, 4, 0);
	ZL_CheckResult (L, zl_api->Trace (zl_ctx, &q, &hit), "trace");
	lua_createtable (L, 0, 5);
	lua_pushnumber (L, hit.fraction); lua_setfield (L, -2, "fraction");
	ZL_PushVec (L, hit.endpos); lua_setfield (L, -2, "endpos");
	ZL_PushVec (L, hit.normal); lua_setfield (L, -2, "normal");
	lua_pushboolean (L, hit.startsolid); lua_setfield (L, -2, "startsolid");
	if (hit.ent) { lua_pushinteger (L, (lua_Integer) hit.ent); lua_setfield (L, -2, "ent"); }
	return 1;
}

static int L_find (lua_State *L)
{
	zentity_t out;
	ZL_CheckResult (L, zl_api->Find (zl_ctx, ZSTR_CLASSNAME, luaL_checkstring (L, 1), (zentity_t) luaL_optinteger (L, 2, 0), &out), "find");
	if (out)
		lua_pushinteger (L, (lua_Integer) out);
	else
		lua_pushnil (L);
	return 1;
}

/* ---- per-player values for the client scripts (HUD etc.) ----
   Kept here and (re)sent over the reliable channel, so a reconnect, a level
   load or packet loss never leaves the HUD stale. Only clients that announced
   Zero script support ("zcap") get them; others never see the command. */
#define ZL_NETKEYS	64
typedef struct { char key[25]; char val[129]; } zlnet_t;
static zlnet_t	zl_net[MAX_SCOREBOARD + 1][ZL_NETKEYS];	/* [0] = everyone, [n] = client n-1 */
static int	zl_caps[MAX_SCOREBOARD];

static void ZL_NetSendOne (int cl, const zlnet_t *n)
{
	client_t *c = &svs.clients[cl];
	if (!sv.active || cl >= svs.maxclients || !c->active || !(zl_caps[cl] & 1))
		return;
	MSG_WriteByte (&c->message, svc_stufftext);
	MSG_WriteString (&c->message, va ("zlnet %s \"%s\"\n", n->key, n->val));
}

static void ZL_NetResend (int cl)
{
	int k;
	for (k = 0; k < ZL_NETKEYS; k++)
	{
		if (zl_net[0][k].key[0])
			ZL_NetSendOne (cl, &zl_net[0][k]);
		if (zl_net[cl + 1][k].key[0])
			ZL_NetSendOne (cl, &zl_net[cl + 1][k]);
	}
}

/* host_cmd.c "zcap" from a connecting client */
void ZeroLua_ClientCaps (int clientnum, int caps)
{
	if (clientnum < 0 || clientnum >= MAX_SCOREBOARD)
		return;
	zl_caps[clientnum] = caps;
	Con_DPrintf ("client %d: zero script caps %d\n", clientnum, caps);
	ZL_NetResend (clientnum);
}

static int L_net_set (lua_State *L)
{
	lua_Integer	who = luaL_checkinteger (L, 1);
	const char	*key = luaL_checkstring (L, 2);
	const char	*val, *p;
	int		slot, k, freek = -1, i;
	zlnet_t		*n;

	luaL_tolstring (L, 3, NULL);
	val = lua_tostring (L, -1);
	for (p = key; *p; p++)
		if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_'))
			return luaL_error (L, "net_set: key must be a-z, 0-9, _");
	if (!*key || strlen (key) > 24)
		return luaL_error (L, "net_set: key length 1..24");
	if (strlen (val) > 128 || strpbrk (val, "\"\n\r"))
		return luaL_error (L, "net_set: value too long or has quotes / newlines");
	if (who == 0)
		slot = 0;
	else
	{
		edict_t *e = Zero_EntFromId ((zentity_t) who);
		int num = e ? NUM_FOR_EDICT (e) : 0;
		if (num < 1 || num > svs.maxclients)
			return luaL_error (L, "net_set: not a player (use 0 for everyone)");
		slot = num;
	}
	for (k = 0; k < ZL_NETKEYS; k++)
	{
		if (!strcmp (zl_net[slot][k].key, key))
			break;
		if (!zl_net[slot][k].key[0] && freek < 0)
			freek = k;
	}
	if (k == ZL_NETKEYS)
	{
		if (freek < 0)
			return luaL_error (L, "net_set: more than %d keys", ZL_NETKEYS);
		k = freek;
	}
	n = &zl_net[slot][k];
	if (!strcmp (n->key, key) && !strcmp (n->val, val))
		return 0;	/* unchanged: nothing to send */
	q_strlcpy (n->key, key, sizeof (n->key));
	q_strlcpy (n->val, val, sizeof (n->val));
	if (slot)
		ZL_NetSendOne (slot - 1, n);
	else
		for (i = 0; i < svs.maxclients; i++)
			ZL_NetSendOne (i, n);
	return 0;
}

/* ---- rigid-body props (zero_phys_sv.c) ---- */
static int L_phys_box (lua_State *L)
{
	zentity_t	id = ZL_CheckOwned (L, 1);
	float		mass = (float) luaL_optnumber (L, 2, 30), half[3];
	int		has = !lua_isnoneornil (L, 3);
	if (has) ZL_CheckVec (L, 3, half);
	if (!Zero_PhysAddProp (Zero_EntFromId (id), 2 /* ZPHYS_BOX */, has ? half : NULL, mass))
		return luaL_error (L, "phys_box: no room (128 bodies) or no model");
	return 0;
}

static int L_phys_sphere (lua_State *L)
{
	zentity_t	id = ZL_CheckOwned (L, 1);
	float		r[3] = {(float) luaL_checknumber (L, 2), 0, 0};
	if (!Zero_PhysAddProp (Zero_EntFromId (id), 0 /* ZPHYS_SPHERE */, r, (float) luaL_optnumber (L, 3, 20)))
		return luaL_error (L, "phys_sphere: no room (128 bodies)");
	return 0;
}

static int L_phys_impulse (lua_State *L)
{
	zentity_t	id = ZL_CheckId (L, 1);
	float		imp[3], at[3];
	int		has = !lua_isnoneornil (L, 3);
	ZL_CheckVec (L, 2, imp);
	if (has) ZL_CheckVec (L, 3, at);
	lua_pushboolean (L, Zero_PhysImpulse (Zero_EntFromId (id), imp, has ? at : NULL));
	return 1;
}

static int L_phys_blast (lua_State *L)
{
	float o[3];
	ZL_CheckVec (L, 1, o);
	Zero_PhysBlast (o, (float) luaL_checknumber (L, 2), (float) luaL_checknumber (L, 3));
	return 0;
}

static int L_phys_remove (lua_State *L)
{
	Zero_PhysRemoveProp (Zero_EntFromId (ZL_CheckOwned (L, 1)));
	return 0;
}

/* ---- creatures: sequences, movement, damage (0.5.7) ---- */

int Zero_SkelSvFindSeq (edict_t *e, const char *name);
qboolean Zero_SkelSvSeq (edict_t *e, int seq);
qboolean Zero_SkelSvSeqInfo (edict_t *e, const char **name, int *index, double *time, double *duration, qboolean *done);
qboolean Zero_SkelSvAttachment (edict_t *e, const char *name, float out[3]);
int Zero_SkelSvHitRay (edict_t *e, const float start[3], const float dir[3], const char **part, float point[3]);
qboolean SV_movestep (edict_t *ent, vec3_t move, qboolean relink);
static qboolean ZL_PCall (int nargs, int nresults);
int Zero_QCFunction (const char *name);
int *Zero_QCGlobalInt (const char *name);

static void ZL_SetFuncField (edict_t *e, const char *field, int value)
{
	eval_t *v = GetEdictFieldValue (e, field);
	if (v)
		v->function = value;
}

static edict_t *ZL_Edict (lua_State *L, int idx, qboolean owned)
{
	zentity_t id = owned ? ZL_CheckOwned (L, idx) : ZL_CheckId (L, idx);
	edict_t *e = Zero_EntFromId (id);
	if (!e || e->free)
		luaL_error (L, "entity %I is gone", (lua_Integer) id);
	return e;
}

static int L_seq (lua_State *L)
{
	edict_t	*e = ZL_Edict (L, 1, true);
	int	seq = lua_type (L, 2) == LUA_TNUMBER ? (int) lua_tointeger (L, 2) : Zero_SkelSvFindSeq (e, luaL_checkstring (L, 2));
	if (!Zero_SkelSvSeq (e, seq))
		return luaL_error (L, "seq: no sequence '%s' on this model", lua_tostring (L, 2));
	lua_pushinteger (L, seq);
	return 1;
}

static int L_seq_info (lua_State *L)
{
	edict_t		*e = ZL_Edict (L, 1, false);
	const char	*name;
	int		index;
	double		t, dur;
	qboolean	done;
	if (!Zero_SkelSvSeqInfo (e, &name, &index, &t, &dur, &done))
	{
		lua_pushnil (L);
		return 1;
	}
	lua_createtable (L, 0, 5);
	lua_pushstring (L, name); lua_setfield (L, -2, "name");
	lua_pushinteger (L, index); lua_setfield (L, -2, "index");
	lua_pushnumber (L, t); lua_setfield (L, -2, "time");
	lua_pushnumber (L, dur); lua_setfield (L, -2, "duration");
	lua_pushboolean (L, done); lua_setfield (L, -2, "done");
	return 1;
}

/* Quake monster walking: steps up stairs, will not walk off ledges */
static int L_walkmove (lua_State *L)
{
	edict_t	*e = ZL_Edict (L, 1, true);
	float	yaw = DEG2RAD ((float) luaL_checknumber (L, 2)), dist = (float) luaL_checknumber (L, 3);
	vec3_t	move;
	int	oldself = pr_global_struct->self;
	qboolean ok;
	if (e->v.movetype != MOVETYPE_STEP)
		e->v.movetype = MOVETYPE_STEP;
	if (!((int) e->v.flags & (FL_ONGROUND | FL_FLY | FL_SWIM)))
	{
		lua_pushboolean (L, 0);
		return 1;
	}
	move[0] = cosf (yaw) * dist;
	move[1] = sinf (yaw) * dist;
	move[2] = 0;
	ok = SV_movestep (e, move, true);	/* may touch triggers: QuakeC runs, with its own self */
	pr_global_struct->self = oldself;
	lua_pushboolean (L, ok);
	return 1;
}

static int L_droptofloor (lua_State *L)
{
	edict_t	*e = ZL_Edict (L, 1, true);
	vec3_t	end;
	trace_t	tr;
	VectorCopy (e->v.origin, end);
	end[2] -= 256;
	tr = SV_Move (e->v.origin, e->v.mins, e->v.maxs, end, MOVE_NORMAL, e);
	if (tr.fraction == 1 || tr.allsolid)
	{
		lua_pushboolean (L, 0);
		return 1;
	}
	VectorCopy (tr.endpos, e->v.origin);
	SV_LinkEdict (e, false);
	e->v.flags = (int) e->v.flags | FL_ONGROUND;
	e->v.groundentity = EDICT_TO_PROG (tr.ent);
	if (e->v.movetype == MOVETYPE_NONE)
		e->v.movetype = MOVETYPE_STEP;
	lua_pushboolean (L, 1);
	return 1;
}

/* the game's damage rules see this entity: QuakeC T_Damage, armour, weapons, explosions.
   Its th_pain / th_die come back to the script as "damage" / "die". Not FL_MONSTER:
   QuakeC would try to run its monster AI on it. */
static int L_takedamage (lua_State *L)
{
	edict_t *e = ZL_Edict (L, 1, true);
	float hp = (float) luaL_optnumber (L, 2, 50);
	if (hp > 0)
	{
		e->v.takedamage = DAMAGE_AIM;
		e->v.health = hp;
		ZL_SetFuncField (e, "th_pain", ZQC_MARK_BASE + ZQC_MARK_PAIN);
		ZL_SetFuncField (e, "th_die", ZQC_MARK_BASE + ZQC_MARK_DIE);
		if (e->v.solid == SOLID_NOT || e->v.solid == SOLID_TRIGGER)
			e->v.solid = SOLID_SLIDEBOX;
	}
	else
		e->v.takedamage = DAMAGE_NO;
	SV_LinkEdict (e, false);
	return 0;
}

static int L_damage (lua_State *L)
{
	edict_t		*targ = ZL_Edict (L, 1, false), *att = ZL_Edict (L, 2, false);
	float		amount = (float) luaL_checknumber (L, 3);
	int		f = Zero_QCFunction ("T_Damage");
	int		oldself = pr_global_struct->self, oldother = pr_global_struct->other;
	if (!targ->v.takedamage || !(amount > 0))
		return 0;
	if (!f)
	{
		targ->v.health -= amount;	/* a progs without T_Damage */
		return 0;
	}
	G_INT (OFS_PARM0) = EDICT_TO_PROG (targ);
	G_INT (OFS_PARM1) = EDICT_TO_PROG (att);
	G_INT (OFS_PARM2) = EDICT_TO_PROG (att);
	G_FLOAT (OFS_PARM3) = amount;
	PR_ExecuteProgram (f);
	pr_global_struct->self = oldself;
	pr_global_struct->other = oldother;
	return 0;
}

static void ZL_EyePos (edict_t *e, float out[3])
{
	if (Zero_SkelSvAttachment (e, "eyes", out))
		return;
	VectorCopy (e->v.origin, out);
	out[2] += e->v.view_ofs[2] ? e->v.view_ofs[2] : (e->v.maxs[2] - 6);
}

static int L_can_see (lua_State *L)
{
	edict_t	*e = ZL_Edict (L, 1, false), *t = ZL_Edict (L, 2, false);
	vec3_t	a, b;
	trace_t	tr;
	ZL_EyePos (e, a);
	ZL_EyePos (t, b);
	tr = SV_Move (a, vec3_origin, vec3_origin, b, MOVE_NOMONSTERS, e);
	lua_pushboolean (L, tr.fraction == 1 && !tr.startsolid);
	return 1;
}

static int L_attachment (lua_State *L)
{
	edict_t	*e = ZL_Edict (L, 1, false);
	float	p[3];
	if (!Zero_SkelSvAttachment (e, luaL_checkstring (L, 2), p))
	{
		lua_pushnil (L);
		return 1;
	}
	ZL_PushVec (L, p);
	return 1;
}

static int L_effect (lua_State *L)
{
	const char	*kind = luaL_checkstring (L, 1);
	float		p[3];
	vec3_t		org, zero = {0, 0, 0};
	ZL_CheckVec (L, 2, p);
	VectorCopy (p, org);
	if (!strcmp (kind, "blood"))
	{
		SV_StartParticle (org, zero, 73, 24);
		return 0;
	}
	MSG_WriteByte (&sv.datagram, svc_temp_entity);
	if (!strcmp (kind, "gunshot")) MSG_WriteByte (&sv.datagram, TE_GUNSHOT);
	else if (!strcmp (kind, "spark")) MSG_WriteByte (&sv.datagram, TE_SPIKE);
	else if (!strcmp (kind, "explosion")) MSG_WriteByte (&sv.datagram, TE_EXPLOSION);
	else return luaL_argerror (L, 1, "gunshot, blood, spark or explosion");
	MSG_WriteCoord (&sv.datagram, org[0], sv.protocolflags);
	MSG_WriteCoord (&sv.datagram, org[1], sv.protocolflags);
	MSG_WriteCoord (&sv.datagram, org[2], sv.protocolflags);
	return 0;
}

static int L_muzzleflash (lua_State *L)
{
	edict_t *e = ZL_Edict (L, 1, true);
	e->v.effects = (int) e->v.effects | EF_MUZZLEFLASH;
	return 0;
}

/* where the last hit landed: the trace QuakeC's hitscan just made, else the
   direction from the attacker. Pushes the hit table. */
static void ZL_PushHit (lua_State *L, edict_t *self, edict_t *attacker)
{
	float		start[3], dir[3], point[3];
	const char	*part = "";
	int		group = 0;
	edict_t		*te = PROG_TO_EDICT (pr_global_struct->trace_ent);

	if (attacker && attacker != sv.edicts)
	{
		VectorCopy (attacker->v.origin, start);
		start[2] += attacker->v.view_ofs[2];
	}
	else
		VectorCopy (self->v.origin, start);
	if (te == self && Zero_LagCompHit (self, pr_global_struct->trace_endpos, &group, &part, point, dir))
		;	/* hit on the pose the shooter saw (lag compensation) */
	else if (te == self)
	{
		VectorSubtract (pr_global_struct->trace_endpos, start, dir);
		VectorNormalize (dir);
		group = Zero_SkelSvHitRay (self, start, dir, &part, point);
		if (!group)
			VectorCopy (pr_global_struct->trace_endpos, point);
	}
	else
	{
		/* splash or projectile: from the attacker towards the body centre */
		float c[3];
		VectorAdd (self->v.absmin, self->v.absmax, c);
		VectorScale (c, 0.5f, c);
		VectorSubtract (c, start, dir);
		VectorNormalize (dir);
		VectorCopy (c, point);
	}
	lua_createtable (L, 0, 4);
	lua_pushinteger (L, group); lua_setfield (L, -2, "group");
	lua_pushstring (L, part); lua_setfield (L, -2, "part");
	ZL_PushVec (L, point); lua_setfield (L, -2, "point");
	ZL_PushVec (L, dir); lua_setfield (L, -2, "dir");
}

/* pr_exec.c: QuakeC called a field of a script-owned entity (th_pain, th_die, use ...) */
void Zero_QCMarkerCall (int func)
{
	lua_State	*L = zl.L;
	edict_t		*self = PROG_TO_EDICT (pr_global_struct->self);
	zentity_t	id = Zero_EntId (self);
	int		kind = func - ZQC_MARK_BASE, top, nargs;
	const char	*name;

	if (!L || !ZL_Owned (id))
		return;		/* stale marker (owner gone): behave like SUB_Null */
	switch (kind)
	{
	case ZQC_MARK_PAIN:	name = "damage"; break;
	case ZQC_MARK_DIE:	name = "die"; break;
	case ZQC_MARK_USE:	name = "use"; break;
	case ZQC_MARK_TOUCH:	name = "touch"; break;
	case ZQC_MARK_BLOCKED:	name = "blocked"; break;
	default:		return;
	}
	top = lua_gettop (L);
	lua_rawgeti (L, LUA_REGISTRYINDEX, zl_handlers_ref);
	if (lua_rawgeti (L, -1, (lua_Integer) id) != LUA_TTABLE || lua_getfield (L, -1, name) != LUA_TFUNCTION)
	{
		lua_settop (L, top);
		return;
	}
	lua_remove (L, -2);
	lua_remove (L, -2);
	lua_pushinteger (L, (lua_Integer) id);
	if (kind == ZQC_MARK_PAIN)
	{
		edict_t *att = G_EDICT (OFS_PARM0);
		lua_pushinteger (L, (lua_Integer) Zero_EntId (att));
		lua_pushnumber (L, G_FLOAT (OFS_PARM1));
		ZL_PushHit (L, self, att);
		nargs = 4;
	}
	else if (kind == ZQC_MARK_DIE)
	{
		int	*g = Zero_QCGlobalInt ("damage_attacker");
		edict_t	*att = g ? PROG_TO_EDICT (*g) : sv.edicts;
		lua_pushinteger (L, (lua_Integer) Zero_EntId (att));
		ZL_PushHit (L, self, att);
		nargs = 3;
	}
	else
	{
		edict_t *o = PROG_TO_EDICT (pr_global_struct->other);
		if (kind == ZQC_MARK_USE)
		{
			int *g = Zero_QCGlobalInt ("activator");
			if (g)
				o = PROG_TO_EDICT (*g);
		}
		lua_pushinteger (L, (lua_Integer) Zero_EntId (o));
		nargs = 2;
	}
	ZL_PCall (nargs, 0);
	if (zl.L)
		lua_settop (zl.L, top);
}

/* ---- player weapons in Lua (0.6.3) ----
   engine.claim_weapons(true): the attack button and impulses no longer reach the
   QuakeC weapon code; game.player_input(player, input) gets them once per player
   command instead (zero_pmove_sv.c / sv_phys.c call ZeroLua_PlayerInput before
   PlayerPostThink). The view model and its sequence are then the script's. */

trace_t Zero_LagCompTrace (vec3_t v1, vec3_t v2, int nomonsters, edict_t *passent);
zskel_model_t *Zero_SkelLibModel (qmodel_t *m);
void Zero_SkelSvOverrideClear (edict_t *e);

static qboolean ZL_GetHook (const char *table, const char *name);
static void ZL_CallHook (const char *name, zentity_t ent, qboolean with_ent);
static qboolean	zl_claimed;
typedef struct
{
	qboolean	spawned;	/* PutClientInServer ran: game.player_spawn at the next command */
	qboolean	prev_attack;
	char		vmodel[MAX_QPATH];
	int		vseq, vtoggle;
	double		vstart, vdur;
	qboolean	vloop, vset;
} zl_weapon_t;
static zl_weapon_t	zl_wp[MAX_SCOREBOARD];

int zqc_spawn_fn;

void Zero_QCPlayerSpawned (void)
{
	edict_t	*e = PROG_TO_EDICT (pr_global_struct->self);
	int	slot = ZL_PlayerSlot (e);
	if (slot >= 0)
		zl_wp[slot].spawned = true;
}

/* engine.cvar(name) -> number, string (read only; no passwords) */
static int L_cvar (lua_State *L)
{
	const char	*name = luaL_checkstring (L, 1);
	cvar_t		*v;
	if (q_strcasestr (name, "password") || q_strcasestr (name, "rcon"))
		return luaL_error (L, "cvar: '%s' is not readable", name);
	v = Cvar_FindVar (name);
	if (!v)
	{
		lua_pushnil (L);
		return 1;
	}
	lua_pushnumber (L, v->value);
	lua_pushstring (L, v->string);
	return 2;
}

static int L_claim_weapons (lua_State *L)
{
	zl_claimed = lua_toboolean (L, 1);
	return 0;
}

/* returns true when the script took the impulse */
qboolean ZeroLua_PlayerInput (edict_t *ent, double dt)
{
	lua_State	*L = zl.L;
	int		slot = ZL_PlayerSlot (ent), impulse, top;
	qboolean	attack, pressed, took = false;

	if (!L || slot < 0)
		return false;
	if (zl_wp[slot].spawned)
	{
		zl_wp[slot].spawned = false;
		ZL_CallHook ("player_spawn", Zero_EntId (ent), true);
		if (!zl.L)
			return false;
	}
	if (!zl_claimed)
		return false;
	if (ent->v.health <= 0 || ent->v.deadflag)
	{
		zl_wp[slot].prev_attack = true;	/* the click that respawns must not also fire */
		return false;			/* QuakeC's death think wants the buttons */
	}
	attack = ent->v.button0 != 0;
	pressed = attack && !zl_wp[slot].prev_attack;
	zl_wp[slot].prev_attack = attack;
	impulse = (int) ent->v.impulse;
	ent->v.button0 = 0;		/* QuakeC's W_WeaponFrame must not fire */
	if (!ZL_GetHook (NULL, "player_input"))
	{
		ent->v.impulse = 0;
		return true;
	}
	top = lua_gettop (L) - 1;
	lua_pushinteger (L, (lua_Integer) Zero_EntId (ent));
	lua_createtable (L, 0, 5);
	lua_pushboolean (L, attack); lua_setfield (L, -2, "attack");
	lua_pushboolean (L, pressed); lua_setfield (L, -2, "attack_pressed");
	lua_pushinteger (L, impulse); lua_setfield (L, -2, "impulse");
	lua_pushnumber (L, dt); lua_setfield (L, -2, "dt");
	lua_pushnumber (L, sv.time); lua_setfield (L, -2, "time");
	if (ZL_PCall (2, 1) && zl.L)
	{
		took = lua_toboolean (zl.L, -1);
		lua_settop (zl.L, top);
	}
	/* an impulse the script did not take (cheats: impulse 9, 255 ...) goes on to QuakeC */
	ent->v.impulse = took ? 0 : impulse;
	return took;
}

/* sv_main.c, before the client data is written: the script's view model */
void ZeroLua_ApplyViewModel (edict_t *ent)
{
	int slot = ZL_PlayerSlot (ent);
	zl_weapon_t *w;
	if (!zl.L || !zl_claimed || slot < 0 || !zl_wp[slot].vset)
		return;
	w = &zl_wp[slot];
	ent->v.weaponmodel = PR_SetEngineString (w->vmodel);
	ent->v.weaponframe = (w->vseq & 127) | (w->vtoggle ? 128 : 0);
}

static void ZL_AimVectors (edict_t *e, vec3_t org, vec3_t f, vec3_t r, vec3_t u)
{
	VectorAdd (e->v.origin, e->v.view_ofs, org);
	AngleVectors (e->v.v_angle, f, r, u);
}

static int L_aim (lua_State *L)
{
	edict_t	*e = ZL_Edict (L, 1, false);
	vec3_t	org, f, r, u;
	ZL_AimVectors (e, org, f, r, u);
	lua_createtable (L, 0, 4);
	ZL_PushVec (L, org); lua_setfield (L, -2, "origin");
	ZL_PushVec (L, f); lua_setfield (L, -2, "forward");
	ZL_PushVec (L, r); lua_setfield (L, -2, "right");
	ZL_PushVec (L, u); lua_setfield (L, -2, "up");
	return 1;
}

static int L_view_kick (lua_State *L)
{
	edict_t *e = ZL_Edict (L, 1, false);
	e->v.punchangle[0] -= (float) luaL_checknumber (L, 2);	/* positive = muzzle up */
	return 0;
}

static int L_viewmodel (lua_State *L)
{
	edict_t		*e = ZL_Edict (L, 1, false);
	const char	*m = luaL_checkstring (L, 2);
	int		slot = ZL_PlayerSlot (e);
	if (slot < 0)
		return luaL_error (L, "viewmodel: not a player");
	if (*m && SV_ModelIndex (m) <= 0)
		return luaL_error (L, "viewmodel: '%s' is not precached", m);
	if (strcmp (zl_wp[slot].vmodel, m))
	{
		q_strlcpy (zl_wp[slot].vmodel, m, sizeof (zl_wp[slot].vmodel));
		zl_wp[slot].vseq = 0;
		zl_wp[slot].vstart = sv.time;
		zl_wp[slot].vdur = 0;
	}
	zl_wp[slot].vset = true;
	return 0;
}

static int L_viewanim (lua_State *L)
{
	edict_t		*e = ZL_Edict (L, 1, false);
	int		slot = ZL_PlayerSlot (e), mi, seq;
	qboolean	restart = lua_toboolean (L, 3);
	zskel_model_t	*m;
	zl_weapon_t	*w;
	if (slot < 0 || !zl_wp[slot].vset || !zl_wp[slot].vmodel[0])
		return luaL_error (L, "viewanim: set engine.viewmodel first");
	w = &zl_wp[slot];
	mi = SV_ModelIndex (w->vmodel);
	m = (mi > 0) ? Zero_SkelLibModel (sv.models[mi]) : NULL;
	if (lua_type (L, 2) == LUA_TNUMBER)
		seq = (int) lua_tointeger (L, 2);
	else
	{
		const char *name = luaL_checkstring (L, 2);
		for (seq = 0; m && seq < m->num_sequences; seq++)
			if (!q_strcasecmp (m->sequences[seq].name, name))
				break;
		if (!m || seq == m->num_sequences)
		{
			lua_pushnil (L);	/* no such sequence: keep the current one, the script falls back */
			return 1;
		}
	}
	if (seq < 0 || seq > 127 || (m && seq >= m->num_sequences))
	{
		lua_pushnil (L);
		return 1;
	}
	if (seq != w->vseq || restart)
	{
		if (seq == w->vseq)
			w->vtoggle ^= 1;	/* the same sequence again: the client restarts it */
		w->vseq = seq;
		w->vstart = sv.time;
		w->vdur = 0;
		w->vloop = false;
		if (m)
		{
			float fps = m->sequences[seq].fps > 0 ? m->sequences[seq].fps : 10;
			w->vdur = m->sequences[seq].num_frames / fps;
			w->vloop = m->sequences[seq].loop;
		}
	}
	lua_pushinteger (L, seq);
	return 1;
}

static int L_viewanim_info (lua_State *L)
{
	edict_t		*e = ZL_Edict (L, 1, false);
	int		slot = ZL_PlayerSlot (e), mi;
	zl_weapon_t	*w;
	zskel_model_t	*m;
	double		t;
	if (slot < 0 || !zl_wp[slot].vset)
	{
		lua_pushnil (L);
		return 1;
	}
	w = &zl_wp[slot];
	mi = SV_ModelIndex (w->vmodel);
	m = (mi > 0) ? Zero_SkelLibModel (sv.models[mi]) : NULL;
	t = sv.time - w->vstart;
	lua_createtable (L, 0, 4);
	lua_pushstring (L, (m && w->vseq < m->num_sequences) ? m->sequences[w->vseq].name : ""); lua_setfield (L, -2, "name");
	lua_pushnumber (L, t); lua_setfield (L, -2, "time");
	lua_pushnumber (L, w->vdur); lua_setfield (L, -2, "duration");
	lua_pushboolean (L, !w->vloop && t >= w->vdur); lua_setfield (L, -2, "done");
	return 1;
}

/* one trace from the shooter's eye, lag compensated when he is running a command */
static trace_t ZL_ShotTrace (edict_t *shooter, vec3_t start, vec3_t end)
{
	return Zero_LagCompTrace (start, end, MOVE_NORMAL, shooter);
}

/* the hit's group / part on the pose that was hit */
static void ZL_HitInfo (edict_t *te, const trace_t *tr, vec3_t start, vec3_t dir, int *group, const char **part, float point[3])
{
	float d[3];
	*group = 0;
	*part = "";
	VectorCopy (tr->endpos, point);
	if (!te || te == sv.edicts)
		return;
	if (Zero_LagCompHit (te, tr->endpos, group, part, point, d))
		return;
	*group = Zero_SkelSvHitRay (te, start, dir, part, point);
	if (!*group)
		VectorCopy (tr->endpos, point);
}

static void ZL_PushShotHit (lua_State *L, edict_t *te, const trace_t *tr, int group, const char *part, const float *point)
{
	lua_createtable (L, 0, 5);
	if (te && te != sv.edicts)
	{
		lua_pushinteger (L, (lua_Integer) Zero_EntId (te));
		lua_setfield (L, -2, "ent");
	}
	ZL_PushVec (L, point); lua_setfield (L, -2, "point");
	ZL_PushVec (L, tr->plane.normal); lua_setfield (L, -2, "normal");
	lua_pushinteger (L, group); lua_setfield (L, -2, "group");
	lua_pushstring (L, part); lua_setfield (L, -2, "part");
}

static void ZL_TempEnt (int type, const vec3_t org)
{
	MSG_WriteByte (&sv.datagram, svc_temp_entity);
	MSG_WriteByte (&sv.datagram, type);
	MSG_WriteCoord (&sv.datagram, org[0], sv.protocolflags);
	MSG_WriteCoord (&sv.datagram, org[1], sv.protocolflags);
	MSG_WriteCoord (&sv.datagram, org[2], sv.protocolflags);
}

/* QuakeC T_Damage (armour, knockback, death) with the hit's trace globals set, so a
   Lua creature's damage event sees where it was hit */
static void ZL_ApplyDamage (edict_t *targ, edict_t *att, float amount, const trace_t *tr)
{
	int	f = Zero_QCFunction ("T_Damage");
	int	oldself = pr_global_struct->self, oldother = pr_global_struct->other;
	if (!targ->v.takedamage || !(amount > 0))
		return;
	pr_global_struct->trace_ent = EDICT_TO_PROG (targ);
	VectorCopy (tr->endpos, pr_global_struct->trace_endpos);
	if (!f)
	{
		targ->v.health -= amount;
		return;
	}
	G_INT (OFS_PARM0) = EDICT_TO_PROG (targ);
	G_INT (OFS_PARM1) = EDICT_TO_PROG (att);
	G_INT (OFS_PARM2) = EDICT_TO_PROG (att);
	G_FLOAT (OFS_PARM3) = amount;
	PR_ExecuteProgram (f);
	pr_global_struct->self = oldself;
	pr_global_struct->other = oldother;
}

#define ZL_MAX_PELLETS	32
static int L_fire_bullets (lua_State *L)
{
	edict_t		*e = ZL_Edict (L, 1, false);
	vec3_t		org, f, r, u, dir, end;
	float		sx = 0, sy = 0, range = 4096, damage = 10;
	int		count = 1, i, k, nt = 0, onhit;
	struct { edict_t *ent; float dmg; trace_t tr; } targ[ZL_MAX_PELLETS];

	luaL_checktype (L, 2, LUA_TTABLE);
	ZL_AimVectors (e, org, f, r, u);
	if (lua_getfield (L, 2, "count") == LUA_TNUMBER) count = (int) lua_tointeger (L, -1);
	lua_pop (L, 1);
	if (lua_getfield (L, 2, "range") == LUA_TNUMBER) range = (float) lua_tonumber (L, -1);
	lua_pop (L, 1);
	if (lua_getfield (L, 2, "damage") == LUA_TNUMBER) damage = (float) lua_tonumber (L, -1);
	lua_pop (L, 1);
	if (lua_getfield (L, 2, "spread") == LUA_TTABLE)
	{
		lua_getfield (L, -1, "x"); sx = (float) luaL_optnumber (L, -1, 0); lua_pop (L, 1);
		lua_getfield (L, -1, "y"); sy = (float) luaL_optnumber (L, -1, 0); lua_pop (L, 1);
	}
	lua_pop (L, 1);
	if (lua_getfield (L, 2, "from") == LUA_TTABLE)
		ZL_CheckVec (L, lua_gettop (L), org);
	lua_pop (L, 1);
	if (lua_getfield (L, 2, "dir") == LUA_TTABLE)
	{
		ZL_CheckVec (L, lua_gettop (L), f);
		VectorNormalize (f);
	}
	lua_pop (L, 1);
	onhit = lua_getfield (L, 2, "on_hit") == LUA_TFUNCTION ? lua_gettop (L) : 0;
	if (!onhit)
		lua_pop (L, 1);
	count = CLAMP (1, count, ZL_MAX_PELLETS);

	lua_createtable (L, count, 0);	/* the hits */
	for (i = 0; i < count; i++)
	{
		trace_t		tr;
		edict_t		*te;
		int		group;
		const char	*part;
		float		point[3], dmg = damage;
		/* Quake's crandom spread, on the game's random stream */
		float		cx = (float) (ZL_Rand01 () * 2 - 1) + (float) (ZL_Rand01 () * 2 - 1);
		float		cy = (float) (ZL_Rand01 () * 2 - 1) + (float) (ZL_Rand01 () * 2 - 1);
		cx *= 0.5f; cy *= 0.5f;
		for (k = 0; k < 3; k++)
			dir[k] = f[k] + cx * sx * r[k] + cy * sy * u[k];
		VectorNormalize (dir);
		VectorMA (org, range, dir, end);
		tr = ZL_ShotTrace (e, org, end);
		if (tr.fraction == 1.0f)
			continue;
		te = tr.ent;
		ZL_HitInfo (te, &tr, org, dir, &group, &part, point);
		ZL_PushShotHit (L, te, &tr, group, part, point);
		if (onhit)
		{
			lua_pushvalue (L, onhit);
			lua_pushvalue (L, -2);
			lua_call (L, 1, 1);
			if (lua_isnumber (L, -1))
				dmg = (float) lua_tonumber (L, -1);
			lua_pop (L, 1);
		}
		lua_rawseti (L, -2, (lua_Integer) lua_rawlen (L, -2) + 1);
		if (te && te != sv.edicts && te->v.takedamage)
		{
			vec3_t bp;
			VectorMA (tr.endpos, -4, dir, bp);
			SV_StartParticle (bp, vec3_origin, 73, 12);	/* blood */
			for (k = 0; k < nt && targ[k].ent != te; k++)
				;
			if (k == nt)
			{
				targ[nt].ent = te;
				targ[nt].dmg = 0;
				targ[nt].tr = tr;
				nt++;
			}
			targ[k].dmg += dmg;
		}
		else
		{
			vec3_t sp;
			VectorMA (tr.endpos, -1, dir, sp);
			ZL_TempEnt (TE_GUNSHOT, sp);	/* bullet hole (decal) and puff */
		}
	}
	/* one T_Damage per target, after all the traces (Quake's multidamage) */
	for (k = 0; k < nt; k++)
		if (!targ[k].ent->free)
			ZL_ApplyDamage (targ[k].ent, e, targ[k].dmg, &targ[k].tr);
	return 1;
}

static int L_melee (lua_State *L)
{
	edict_t		*e = ZL_Edict (L, 1, false);
	float		range = (float) luaL_optnumber (L, 2, 64), damage = (float) luaL_optnumber (L, 3, 20);
	vec3_t		org, f, r, u, end;
	trace_t		tr;
	int		group;
	const char	*part;
	float		point[3];
	ZL_AimVectors (e, org, f, r, u);
	VectorMA (org, range, f, end);
	tr = ZL_ShotTrace (e, org, end);
	if (tr.fraction == 1.0f)
	{
		lua_pushnil (L);
		return 1;
	}
	ZL_HitInfo (tr.ent, &tr, org, f, &group, &part, point);
	ZL_PushShotHit (L, tr.ent, &tr, group, part, point);
	if (tr.ent && tr.ent != sv.edicts && tr.ent->v.takedamage)
	{
		SV_StartParticle (tr.endpos, vec3_origin, 73, 20);
		ZL_ApplyDamage (tr.ent, e, damage, &tr);
	}
	else
	{
		vec3_t sp;
		VectorMA (tr.endpos, -1, f, sp);
		ZL_TempEnt (TE_ZERO_MELEE, sp);	/* dust, no bullet hole */
	}
	return 1;
}

/* player slots (1..maxclients) are stable across a savegame load, entity ids are not */
static int L_player (lua_State *L)
{
	lua_Integer n = luaL_checkinteger (L, 1);
	if (n < 1 || n > svs.maxclients)
		lua_pushnil (L);
	else
		lua_pushinteger (L, (lua_Integer) Zero_EntId (EDICT_NUM (n)));
	return 1;
}

static int L_slot (lua_State *L)
{
	edict_t *e = Zero_EntFromId ((zentity_t) luaL_checkinteger (L, 1));
	int n = e ? NUM_FOR_EDICT (e) : 0;
	if (n < 1 || n > svs.maxclients)
		lua_pushnil (L);
	else
		lua_pushinteger (L, n);
	return 1;
}

/* ---- levels ----
   What game.persist(next) returned when the last level ended, as a Lua literal. It lives exactly as
   long as the player's spawn parms: written by a level change, kept by "restart", cleared by "map"
   (a new game), stored in and restored from the .zls beside a savegame. */
static char	*zl_persist;		/* malloc'd, NULL = nothing carried over */
static int	zl_loading;		/* a savegame is being restored: no map_start, load() later */
static qboolean	zl_map_ending;		/* inside game.map_end */

static void ZL_SetPersist (const char *literal)
{
	free (zl_persist);
	zl_persist = (literal && strcmp (literal, "nil")) ? strdup (literal) : NULL;
}

void ZeroLua_NewGame (void)
{
	zl_loading = 0;		/* still set when the last load ended in Host_Error */
	ZL_SetPersist (NULL);
}

/* pushes a function that evaluates plain data: "return " + text, text chunks only, no environment.
   On a syntax error the message is pushed instead and false returned. */
static qboolean ZL_LoadLiteral (lua_State *L, const char *text, const char *name)
{
	size_t	n = strlen (text);
	char	*chunk = (char *) malloc (n + 8);
	int	r;
	if (!chunk)
		Sys_Error ("ZL_LoadLiteral: out of memory");
	memcpy (chunk, "return ", 7);
	memcpy (chunk + 7, text, n + 1);
	r = luaL_loadbufferx (L, chunk, n + 7, name, "t");
	free (chunk);
	if (r != LUA_OK)
		return false;
	lua_newtable (L);
	lua_setupvalue (L, -2, 1);
	return true;
}

/* engine.persisted() -> a fresh copy of what the previous level handed over, or nil */
static int L_persisted (lua_State *L)
{
	if (!zl_persist)
	{
		lua_pushnil (L);
		return 1;
	}
	if (!ZL_LoadLiteral (L, zl_persist, "=persisted"))
		return lua_error (L);
	lua_call (L, 0, 1);
	return 1;
}

/* engine.changelevel(map) -> true, or false when a level change is already under way */
static int L_changelevel (lua_State *L)
{
	const char *name = luaL_checkstring (L, 1), *p;
	for (p = name; *p; p++)		/* it becomes a console command */
		if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_' || *p == '-'))
			return luaL_error (L, "changelevel: bad map name '%s' (use letters, 0-9, _, -)", name);
	if (!*name || strlen (name) > 48)
		return luaL_error (L, "changelevel: bad map name");
	if (zl_map_ending)
		return luaL_error (L, "changelevel: the map is already ending");
	if (!COM_FileExists (va ("maps/%s.bsp", name), NULL))
		return luaL_error (L, "changelevel: there is no map '%s'", name);
	if (svs.changelevel_issued || zl_loading)	/* same rule as QuakeC's changelevel; and not while a save loads */
	{
		lua_pushboolean (L, 0);
		return 1;
	}
	svs.changelevel_issued = true;
	Cbuf_AddText (va ("changelevel %s\n", name));
	lua_pushboolean (L, 1);
	return 1;
}

static const luaL_Reg zl_engine_funcs[] =
{
	{"log", L_log}, {"time", L_time}, {"random", L_random}, {"players", L_players},
	{"precache_model", L_precache_model}, {"precache_sound", L_precache_sound},
	{"spawn", L_spawn}, {"remove", L_remove}, {"owned", L_owned},
	{"player_set", L_player_set}, {"changelevel", L_changelevel}, {"persisted", L_persisted},
	{"get", L_get}, {"set", L_set}, {"setmodel", L_setmodel}, {"setsize", L_setsize},
	{"think", L_think}, {"on", L_on}, {"sound", L_sound}, {"sound_at", L_sound_at}, {"centerprint", L_centerprint},
	{"trace", L_trace}, {"find", L_find}, {"net_set", L_net_set}, {"player", L_player}, {"slot", L_slot},
	{"phys_box", L_phys_box}, {"phys_sphere", L_phys_sphere}, {"phys_impulse", L_phys_impulse},
	{"phys_blast", L_phys_blast}, {"phys_remove", L_phys_remove},
	{"seq", L_seq}, {"seq_info", L_seq_info}, {"walkmove", L_walkmove}, {"droptofloor", L_droptofloor},
	{"takedamage", L_takedamage}, {"damage", L_damage}, {"can_see", L_can_see}, {"attachment", L_attachment},
	{"effect", L_effect}, {"muzzleflash", L_muzzleflash},
	{"claim_weapons", L_claim_weapons}, {"cvar", L_cvar}, {"aim", L_aim}, {"view_kick", L_view_kick}, {"viewmodel", L_viewmodel},
	{"viewanim", L_viewanim}, {"viewanim_info", L_viewanim_info}, {"fire_bullets", L_fire_bullets}, {"melee", L_melee},
	{NULL, NULL}
};

/* ------------------------------------------------------------ sandbox */

static int ZL_LoadScript (lua_State *L, const char *path)
{
	byte		*buf;
	unsigned int	pathid;
	int		r;
	buf = COM_LoadMallocFile (path, &pathid);
	if (!buf)
		return luaL_error (L, "script not found: %s", path);
	r = luaL_loadbufferx (L, (const char *) buf, com_filesize, va ("@%s", path), "t");	/* text only: no bytecode */
	free (buf);
	if (r != LUA_OK)
		return lua_error (L);
	return 1;
}

static int L_loadscript (lua_State *L)
{
	return ZL_LoadScript (L, luaL_checkstring (L, 1));
}

/* require("name"): only scripts/server/<name>.lua, name = [a-z0-9_] */
static int L_require (lua_State *L)
{
	const char	*name = luaL_checkstring (L, 1);
	const char	*p;
	for (p = name; *p; p++)
		if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '_'))
			return luaL_error (L, "require: bad module name '%s' (use a-z, 0-9, _)", name);
	if (!*name || strlen (name) > 32)
		return luaL_error (L, "require: bad module name");
	lua_getfield (L, LUA_REGISTRYINDEX, "zl_modules");
	if (lua_getfield (L, -1, name) != LUA_TNIL)
		return 1;
	lua_pop (L, 1);
	lua_getfield (L, LUA_REGISTRYINDEX, "zl_dir");
	ZL_LoadScript (L, va ("scripts/%s/%s.lua", lua_tostring (L, -1), name));
	lua_remove (L, -2);
	lua_call (L, 0, 1);
	if (lua_isnil (L, -1))
	{
		lua_pop (L, 1);
		lua_pushboolean (L, 1);
	}
	lua_pushvalue (L, -1);
	lua_setfield (L, -3, name);
	return 1;
}

static void ZL_OpenSandbox (lua_State *L, const luaL_Reg *funcs, const char *dir)
{
	static const char *base_removed[] = {"dofile", "loadfile", "load", "collectgarbage", NULL};
	int i;

	luaL_requiref (L, LUA_GNAME, luaopen_base, 1); lua_pop (L, 1);
	luaL_requiref (L, LUA_COLIBNAME, luaopen_coroutine, 1); lua_pop (L, 1);
	luaL_requiref (L, LUA_TABLIBNAME, luaopen_table, 1); lua_pop (L, 1);
	luaL_requiref (L, LUA_STRLIBNAME, luaopen_string, 1); lua_pop (L, 1);
	luaL_requiref (L, LUA_MATHLIBNAME, luaopen_math, 1); lua_pop (L, 1);
	luaL_requiref (L, LUA_UTF8LIBNAME, luaopen_utf8, 1); lua_pop (L, 1);

	for (i = 0; base_removed[i]; i++)
	{
		lua_pushnil (L);
		lua_setglobal (L, base_removed[i]);
	}
	lua_getglobal (L, "string");
	lua_pushnil (L);
	lua_setfield (L, -2, "dump");	/* no bytecode out either */
	lua_pop (L, 1);
	lua_getglobal (L, "math");
	lua_pushcfunction (L, L_mathrandom);
	lua_setfield (L, -2, "random");
	lua_pushnil (L);
	lua_setfield (L, -2, "randomseed");	/* the engine owns the seed */
	lua_pop (L, 1);

	lua_pushcfunction (L, L_log);
	lua_setglobal (L, "print");
	lua_pushcfunction (L, L_require);
	lua_setglobal (L, "require");
	lua_newtable (L);
	lua_setfield (L, LUA_REGISTRYINDEX, "zl_modules");
	lua_pushstring (L, dir);
	lua_setfield (L, LUA_REGISTRYINDEX, "zl_dir");

	lua_newtable (L);
	luaL_setfuncs (L, funcs, 0);
	if (strcmp (dir, "server"))
	{
		lua_setglobal (L, "engine");
		return;
	}
	lua_pushinteger (L, SOLID_NOT); lua_setfield (L, -2, "SOLID_NOT");
	lua_pushinteger (L, SOLID_TRIGGER); lua_setfield (L, -2, "SOLID_TRIGGER");
	lua_pushinteger (L, SOLID_BBOX); lua_setfield (L, -2, "SOLID_BBOX");
	lua_pushinteger (L, SOLID_BSP); lua_setfield (L, -2, "SOLID_BSP");
	lua_pushinteger (L, MOVETYPE_NONE); lua_setfield (L, -2, "MOVETYPE_NONE");
	lua_pushinteger (L, MOVETYPE_PUSH); lua_setfield (L, -2, "MOVETYPE_PUSH");
	lua_pushinteger (L, MOVETYPE_TOSS); lua_setfield (L, -2, "MOVETYPE_TOSS");
	lua_pushinteger (L, MOVETYPE_FLY); lua_setfield (L, -2, "MOVETYPE_FLY");
	lua_pushinteger (L, MOVETYPE_NOCLIP); lua_setfield (L, -2, "MOVETYPE_NOCLIP");
	lua_pushinteger (L, EF_DIMLIGHT); lua_setfield (L, -2, "EF_DIMLIGHT");
	lua_pushinteger (L, EF_BRIGHTLIGHT); lua_setfield (L, -2, "EF_BRIGHTLIGHT");
	lua_setglobal (L, "engine");
}

static lua_State *ZL_NewStateEx (zlctx_t *c, size_t mem_limit, const luaL_Reg *funcs, const char *dir)
{
	lua_State *L;
	c->mem = c->mem_peak = 0;
	c->mem_limit = mem_limit;
	c->stop_reason[0] = 0;
	c->ticks = 0;
	c->tick_limit = (int) q_max (1.0f, z_lua_quota.value / ZL_HOOKSTEP);
	L = lua_newstate (ZL_Alloc, c);
	if (!L)
		return NULL;
	lua_sethook (L, ZL_Hook, LUA_MASKCOUNT, ZL_HOOKSTEP);
	lua_gc (L, LUA_GCGEN, 0, 0);
	ZL_OpenSandbox (L, funcs, dir);
	return L;
}

static lua_State *ZL_NewState (zlctx_t *c, size_t mem_limit)
{
	return ZL_NewStateEx (c, mem_limit, zl_engine_funcs, "server");
}

/* shared with the client context (zero_cl_lua.c) */
lua_State *ZeroLua_NewSandbox (zlctx_t *c, size_t mem_limit, const luaL_Reg *funcs, const char *dir)
{
	return ZL_NewStateEx (c, mem_limit, funcs, dir);
}

int ZeroLua_LoadScript (lua_State *L, const char *path)
{
	return ZL_LoadScript (L, path);
}

/* ------------------------------------------------------------ calling scripts */

static int ZL_Traceback (lua_State *L)
{
	const char *msg = lua_tostring (L, 1);
	luaL_traceback (L, L, msg ? msg : "(error object is not a string)", 1);
	return 1;
}

static void ZL_Stop (const char *why)
{
	char msg[512];
	q_strlcpy (msg, why, sizeof (msg));
	if (zl.L)
	{
		lua_close (zl.L);
		zl.L = NULL;
	}
	memset (zl_owned, 0, sizeof (zl_owned));
	/* the authoritative game must not run on with half its rules missing */
	Host_Error ("Lua server game stopped: %s", msg);
}

/* call with the function and nargs arguments on the stack */
static qboolean ZL_PCall (int nargs, int nresults)
{
	lua_State	*L = zl.L;
	int		base = lua_gettop (L) - nargs, r;
	double		t0 = Sys_DoubleTime (), ms;

	lua_pushcfunction (L, ZL_Traceback);
	lua_insert (L, base);
	r = lua_pcall (L, nargs, nresults, base);
	lua_remove (L, base);
	ms = (Sys_DoubleTime () - t0) * 1000.0;
	zl.callback_ms += ms;
	if (ms > zl.callback_ms_peak)
		zl.callback_ms_peak = ms;
	zl.calls++;
	if (r != LUA_OK || zl.stop_reason[0])
	{
		char why[512];
		if (zl.stop_reason[0])
			q_snprintf (why, sizeof (why), "%s", zl.stop_reason);
		else
			q_snprintf (why, sizeof (why), "%s", lua_tostring (L, -1) ? lua_tostring (L, -1) : "error");
		Con_Printf ("%s\n", lua_tostring (L, -1) ? lua_tostring (L, -1) : why);
		ZL_Stop (why);
		return false;
	}
	return true;
}

/* push game[name] (or game.classes[name] when classes) if it is a function */
static qboolean ZL_GetHook (const char *table, const char *name)
{
	lua_State *L = zl.L;
	lua_rawgeti (L, LUA_REGISTRYINDEX, zl_game_ref);
	if (!lua_istable (L, -1))
	{
		lua_pop (L, 1);
		return false;
	}
	if (table)
	{
		if (lua_getfield (L, -1, table) != LUA_TTABLE)
		{
			lua_pop (L, 2);
			return false;
		}
		lua_remove (L, -2);
	}
	if (lua_getfield (L, -1, name) != LUA_TFUNCTION)
	{
		lua_pop (L, 2);
		return false;
	}
	lua_remove (L, -2);
	return true;
}

static void ZL_CallHook (const char *name, zentity_t ent, qboolean with_ent)
{
	if (!zl.L || !ZL_GetHook (NULL, name))
		return;
	if (with_ent)
		lua_pushinteger (zl.L, (lua_Integer) ent);
	ZL_PCall (with_ent ? 1 : 0, 0);
}

static void ZL_EntityEvent (const char *kind, zentity_t ent, zentity_t other)
{
	lua_State *L = zl.L;
	int top;
	if (!L)
		return;
	top = lua_gettop (L);	/* may run nested inside a script call: keep its stack */
	lua_rawgeti (L, LUA_REGISTRYINDEX, zl_handlers_ref);
	if (lua_rawgeti (L, -1, (lua_Integer) ent) != LUA_TTABLE || lua_getfield (L, -1, kind) != LUA_TFUNCTION)
	{
		lua_settop (L, top);
		return;
	}
	lua_remove (L, -2);
	lua_remove (L, -2);
	lua_pushinteger (L, (lua_Integer) ent);
	if (other)
		lua_pushinteger (L, (lua_Integer) other);
	else
		lua_pushnil (L);
	ZL_PCall (2, 0);
}

/* ------------------------------------------------------------ context lifecycle */

static void ZL_Close (void)
{
	if (zl.L)
	{
		lua_close (zl.L);
		zl.L = NULL;
	}
	memset (zl_owned, 0, sizeof (zl_owned));
}

/* after Host_Error longjmp'd through a script call the state can't be trusted,
   not even to close it; leak it once rather than crash */
void ZeroLua_Abandon (void)
{
	zl.L = NULL;
	memset (zl_owned, 0, sizeof (zl_owned));
}

/* load scripts/server/main.lua if the game has it; no script = pure QuakeC */
static void ZL_Open (void)
{
	lua_State *L;
	unsigned int pathid;
	byte *probe;

	ZL_Close ();
	zl_claimed = false;
	memset (zl_wp, 0, sizeof (zl_wp));
	probe = COM_LoadMallocFile ("scripts/server/main.lua", &pathid);
	if (!probe)
		return;
	free (probe);

	L = ZL_NewState (&zl, (size_t) (CLAMP (1.0f, z_lua_mem.value, 256.0f) * 1024 * 1024));
	if (!L)
		Host_Error ("Lua: can't create the server context");
	zl.L = L;
	zl.callback_ms = zl.callback_ms_peak = 0;
	zl.calls = 0;
	lua_newtable (L);
	zl_handlers_ref = luaL_ref (L, LUA_REGISTRYINDEX);
	zl.tick_limit *= 10;	/* loading gets ten frames' worth */

	lua_pushcfunction (L, L_loadscript);
	lua_pushstring (L, "scripts/server/main.lua");
	if (!ZL_PCall (1, 1))
		return;
	if (!ZL_PCall (0, 1))	/* run the chunk; it returns the game table */
		return;
	if (!lua_istable (L, -1))
	{
		lua_pop (L, 1);
		lua_getglobal (L, "game");
	}
	if (!lua_istable (L, -1))
	{
		ZL_Stop ("scripts/server/main.lua must return the game table (or set a global 'game')");
		return;
	}
	zl_game_ref = luaL_ref (L, LUA_REGISTRYINDEX);
	Con_DPrintf ("Lua server context: %u KiB after load\n", (unsigned) (zl.mem >> 10));
}

/* pr_edict.c, before QC's spawn function lookup: does Lua want this map entity? */
qboolean ZeroLua_ClaimSpawn (edict_t *ent, const char *classname)
{
	zentity_t id;
	if (!zl.L || !ZL_GetHook ("classes", classname))
		return false;
	id = Zero_EntId (ent);
	ZL_Own (id);
	lua_pushinteger (zl.L, (lua_Integer) id);
	ZL_PCall (1, 0);
	return true;
}

/* ------------------------------------------------------------ composite GameAPI */

static zresult_t LG_Init (zctx_t *ctx)
{
	return zl_qc.Init (ctx);
}

static void LG_Shutdown (zctx_t *ctx)
{
	ZL_Close ();
	zl_qc.Shutdown (ctx);
}

static char zl_mapname[MAX_QPATH];

void ZeroLua_SetLoading (int loading)
{
	zl_loading = loading;
}

int ZeroLua_OwnsEdict (edict_t *e)
{
	return zl.L && ZL_Owned (Zero_EntId (e));
}

static void ZL_CallMapHook (const char *hook)
{
	if (zl.L && ZL_GetHook (NULL, hook))
	{
		lua_pushstring (zl.L, zl_mapname);
		ZL_PCall (1, 0);
	}
}

static zresult_t LG_MapStart (zctx_t *ctx, const zmapdesc_t *map)
{
	zresult_t r;
	zl_map_ending = false;			/* an error inside map_end jumps past its reset */
	memset (zl_net, 0, sizeof (zl_net));
	memset (zl_caps, 0, sizeof (zl_caps));
	q_strlcpy (zl_mapname, map->name, sizeof (zl_mapname));
	ZL_Open ();				/* Lua first, so it can claim map classes */
	zqc_spawn_fn = Zero_QCFunction ("PutClientInServer");
	r = zl_qc.MapStart (ctx, map);
	ZL_CallMapHook ("precache");		/* new map and restored game alike */
	if (!zl_loading)
		ZL_CallMapHook ("map_start");
	ZeroLua_ResetQuota ();
	return r;
}

/* ---- save / load ----
   The .sav stays the classic QuakeC format: Lua-owned entities are written as
   free slots. Beside it, <save>.zls holds the script streams and whatever
   game.save() returned (plain data: tables, strings, numbers, booleans).
   On load the context restarts and game.load(data) rebuilds its entities. */

static const char zl_serializer[] =
	"local seen, out = {}, {}\n"
	"local function ser(v, depth)\n"
	"  local t = type(v)\n"
	"  if t == 'string' or t == 'number' then out[#out+1] = string.format('%q', v)\n"
	"  elseif t == 'boolean' or t == 'nil' then out[#out+1] = tostring(v)\n"
	"  elseif t == 'table' then\n"
	"    if seen[v] then error('save: table cycle') end\n"
	"    if depth > 16 then error('save: nested deeper than 16') end\n"
	"    seen[v] = true\n"
	"    out[#out+1] = '{'\n"
	"    local keys = {}\n"
	"    for k in pairs(v) do\n"
	"      local kt = type(k)\n"
	"      if kt ~= 'string' and kt ~= 'number' and kt ~= 'boolean' then error('save: key of type ' .. kt) end\n"
	"      keys[#keys+1] = k\n"
	"    end\n"
	"    table.sort(keys, function(a, b) local ta, tb = type(a), type(b) if ta ~= tb then return ta < tb end if ta == 'boolean' then return (not a) and b end return a < b end)\n"
	"    for _, k in ipairs(keys) do out[#out+1] = '['; ser(k, depth + 1); out[#out+1] = ']='; ser(v[k], depth + 1); out[#out+1] = ',' end\n"
	"    out[#out+1] = '}'\n"
	"    seen[v] = nil\n"
	"  else error('save: cannot store a ' .. t) end\n"
	"end\n"
	"ser(..., 0)\n"
	"return table.concat(out)\n";

/* calls game.<hook>(arg) and leaves its result on the stack as a literal; returns the literal.
   "nil" (and nothing on the stack) when the game has no such hook, NULL when the script stopped. */
static const char *ZL_LiteralHook (const char *hook, const char *arg)
{
	lua_State *L = zl.L;
	if (!ZL_GetHook (NULL, hook))
		return "nil";
	if (arg)
		lua_pushstring (L, arg);
	if (!ZL_PCall (arg ? 1 : 0, 1))
		return NULL;
	if (luaL_loadbufferx (L, zl_serializer, strlen (zl_serializer), "=serializer", "t") != LUA_OK)
		return NULL;
	lua_insert (L, -2);
	if (!ZL_PCall (1, 1))
		return NULL;
	return lua_tostring (L, -1);
}

/* host_cmd.c, "changelevel": the old level is still complete */
void ZeroLua_LevelChange (const char *nextmap)
{
	const char *data;
	if (!zl.L)
	{
		ZL_SetPersist (NULL);
		return;
	}
	ZeroLua_ResetQuota ();
	data = ZL_LiteralHook ("persist", nextmap);
	if (!zl.L)
		return;
	ZL_SetPersist (data);
	lua_settop (zl.L, 0);
}

/* a fresh context gets its state back: text = "<state>" or "<state> , <persisted>".
   with_persist: the text also decides what the previous level handed over */
static void ZL_Restore (const char *text, qboolean with_persist)
{
	lua_State *L = zl.L;
	ZeroLua_ResetQuota ();
	if (!ZL_LoadLiteral (L, text, "=savegame"))
	{
		ZL_Stop (va ("savegame script data is damaged: %s", lua_tostring (L, -1)));
		return;
	}
	if (!ZL_PCall (0, 2))
		return;
	if (with_persist)
	{
		if (luaL_loadbufferx (L, zl_serializer, strlen (zl_serializer), "=serializer", "t") != LUA_OK)
			return;
		lua_insert (L, -2);
		if (!ZL_PCall (1, 1))
			return;
		ZL_SetPersist (lua_tostring (L, -1));
	}
	lua_pop (L, 1);
	if (ZL_GetHook (NULL, "load"))
	{
		lua_insert (L, -2);
		ZL_PCall (1, 0);
	}
	if (zl.L)
		lua_settop (zl.L, 0);
	ZeroLua_ResetQuota ();
}

/* before the .sav is opened: a failing game.save() must not cost the player the old save */
static char	*zl_savedata;

void ZeroLua_SavePrepare (void)
{
	const char *data;
	free (zl_savedata);
	zl_savedata = NULL;
	if (!zl.L)
		return;
	ZeroLua_ResetQuota ();
	data = ZL_LiteralHook ("save", NULL);
	if (!zl.L)
		return;
	zl_savedata = strdup (data ? data : "nil");
	lua_settop (zl.L, 0);
}

void ZeroLua_Save (const char *savename)
{
	char		path[MAX_OSPATH];
	FILE		*f;
	uint32_t	rng[4];

	q_snprintf (path, sizeof (path), "%s/%s", com_gamedir, savename);
	COM_StripExtension (path, path, sizeof (path));
	q_strlcat (path, ".zls", sizeof (path));
	remove (path);	/* no stale script state next to a new save */
	if (!zl_savedata)
		return;
	f = fopen (path, "w");
	if (!f)
	{
		Con_Printf ("ERROR: couldn't write %s\n", path);
		return;
	}
	Zero_GameRngGet (rng);
	fprintf (f, "ZLS 1\nrng %u %u %u %u\n%s\n", rng[0], rng[1], rng[2], rng[3], zl_savedata);
	if (zl_persist)
		fprintf (f, ", %s\n", zl_persist);	/* a second value; engines before M2a read the first only */
	fclose (f);
	free (zl_savedata);
	zl_savedata = NULL;
}

void ZeroLua_AfterLoad (const char *savename)
{
	char		path[MAX_OSPATH];
	char		*buf, *data;
	long		len;
	uint32_t	rng[4];

	zl_loading = 0;
	ZL_SetPersist (NULL);
	ZL_Open ();		/* fresh context: entities from before the load are gone */
	if (!zl.L)
		return;
	q_snprintf (path, sizeof (path), "%s/%s", com_gamedir, savename);
	COM_StripExtension (path, path, sizeof (path));
	q_strlcat (path, ".zls", sizeof (path));
	buf = (char *) COM_LoadMallocFile_TextMode_OSPath (path, &len);
	if (!buf || strncmp (buf, "ZLS 1\n", 6) || sscanf (buf + 6, "rng %u %u %u %u", &rng[0], &rng[1], &rng[2], &rng[3]) != 4
		|| !(data = strchr (buf + 6, '\n')))
	{
		/* a save without script state (made before scripts were added): start the rules fresh */
		free (buf);
		ZL_CallMapHook ("map_start");
		ZeroLua_ResetQuota ();
		return;
	}
	Zero_GameRngSet (rng);
	ZL_Restore (data + 1, true);
	free (buf);
}

/* ---- z_lua_reload: edited scripts on the running map ----
   The same road as a savegame: game.save() in the old context, game.load(data) in the new one.
   QuakeC's entities, the players and what the previous level handed over stay as they are. */

/* every script the running context has loaded must at least compile, or the old one stays */
static qboolean ZL_ScriptsCompile (void)
{
	lua_State	*L = zl.L, *T;
	zlctx_t		c;
	qboolean	ok = true;

	memset (&c, 0, sizeof (c));
	T = ZL_NewState (&c, zl.mem_limit);
	if (!T)
		return false;
	c.tick_limit *= 10;
	lua_getfield (L, LUA_REGISTRYINDEX, "zl_modules");
	lua_pushnil (L);
	lua_pushliteral (L, "main");	/* main.lua first, then every module: the key is replaced by lua_next */
	for (;;)
	{
		lua_pushcfunction (T, L_loadscript);
		lua_pushstring (T, va ("scripts/server/%s.lua", lua_tostring (L, -1)));
		if (lua_pcall (T, 1, 1, 0) != LUA_OK)
		{
			Con_Printf ("%s\n", lua_tostring (T, -1));
			ok = false;
		}
		lua_settop (T, 0);
		lua_pop (L, 1);
		if (!lua_next (L, -2))
			break;
		lua_pop (L, 1);		/* the module itself; its name is the key */
		lua_pushvalue (L, -1);
	}
	lua_settop (L, 0);
	lua_close (T);
	return ok;
}

static void ZL_Reload_f (void)
{
	const char	*data;
	char		*state;
	qboolean	spawned[MAX_SCOREBOARD];
	int		i;

	if (cmd_source != src_command)
		return;
	if (!sv.active || sv.state != ss_active || !zl.L)
	{
		Con_Printf ("z_lua_reload: no map with server scripts is running\n");
		return;
	}
	if (!ZL_ScriptsCompile ())
	{
		Con_Printf ("z_lua_reload: the old scripts keep running\n");
		return;
	}
	ZeroLua_ResetQuota ();
	if (!ZL_GetHook (NULL, "save"))
	{	/* the map's own entities could not be made again */
		Con_Printf ("z_lua_reload: the scripts have no game.save, restarting the map\n");
		Cbuf_AddText ("restart\n");
		return;
	}
	lua_settop (zl.L, 0);
	data = ZL_LiteralHook ("save", NULL);
	if (!data)
		return;
	state = strdup (data);

	/* the old context's entities go; game.load makes them again */
	for (i = svs.maxclients + 1; i < sv.num_edicts; i++)
	{
		edict_t *e = EDICT_NUM (i);
		if (e->free || !ZeroLua_OwnsEdict (e))
			continue;
		Zero_PhysRemoveProp (e);
		ED_Free (e);
	}
	for (i = 0; i < MAX_SCOREBOARD; i++)
		spawned[i] = zl_wp[i].spawned;
	ZL_Open ();
	for (i = 0; i < MAX_SCOREBOARD; i++)
		zl_wp[i].spawned = spawned[i];	/* a game.player_spawn that is still due */
	ZL_Restore (state, false);
	free (state);
	ZeroLua_ResetQuota ();
	ZeroLuaCL_Reload ();
	Con_Printf ("z_lua_reload: scripts reloaded\n");
}

static void LG_MapEnd (zctx_t *ctx)
{
	zl_map_ending = true;
	ZeroLua_ResetQuota ();
	ZL_CallHook ("map_end", 0, false);
	zl_map_ending = false;
	ZL_Close ();
	zl_qc.MapEnd (ctx);
}

static zresult_t LG_ClientEvent (zctx_t *ctx, const zclientevent_t *ev)
{
	zresult_t r;
	if (ev->kind == ZCL_DISCONNECT)
		ZL_CallHook ("player_leave", ev->player, true);
	r = zl_qc.ClientEvent (ctx, ev);
	if (ev->kind == ZCL_PUT_IN_SERVER)
		ZL_CallHook ("player_join", ev->player, true);
	return r;
}

static zresult_t LG_SimEvents (zctx_t *ctx, const zsimevent_t *ev, uint32_t count)
{
	uint32_t	i;
	zresult_t	r;

	if (!zl.L)
		return zl_qc.SimEvents (ctx, ev, count);	/* no scripts: plain QuakeC */

	for (i = 0; i < count; i++, ev++)
	{
		switch (ev->kind)
		{
		case ZEV_FRAME_START:
			ZeroLua_ResetQuota ();
			r = zl_qc.SimEvents (ctx, ev, 1);
			if (zl.L && !zl_loading && ZL_GetHook (NULL, "tick"))	/* not before map_start or load */
			{
				double t;
				zl_api->Time (zl_ctx, &t);
				lua_pushnumber (zl.L, t);
				lua_pushnumber (zl.L, host_frametime);
				ZL_PCall (2, 0);
			}
			break;
		case ZEV_THINK:
		case ZEV_TOUCH:
		case ZEV_BLOCKED:
			if (ZL_Owned (ev->ent))
			{
				ZL_EntityEvent (ev->kind == ZEV_THINK ? "think" : ev->kind == ZEV_TOUCH ? "touch" : "blocked", ev->ent, ev->other);
				r = ZR_OK;
			}
			else
				r = zl_qc.SimEvents (ctx, ev, 1);
			break;
		default:
			r = zl_qc.SimEvents (ctx, ev, 1);
			break;
		}
		if (r != ZR_OK)
			return r;
	}
	return ZR_OK;
}

zresult_t ZeroLua_GameQuery (const zapirequest_t *req, const zengineapi_t *engine, zgameapi_t *out)
{
	zresult_t r = Zero_CheckEngineTable (req, engine, ZCAP_ENT | ZCAP_TRACE | ZCAP_RANDOM | ZCAP_MEDIA);
	if (r != ZR_OK)
		return r;
	r = ZeroQC_GameQuery (req, engine, &zl_qc);
	if (r != ZR_OK)
		return r;
	zl_api = engine;
	zl_ctx = zg_sv_ctx;
	memset (out, 0, sizeof (*out));
	out->h = zl_qc.h;
	out->h.capabilities |= ZGCAP_LUA;
	out->Init = LG_Init;
	out->Shutdown = LG_Shutdown;
	out->MapStart = LG_MapStart;
	out->MapEnd = LG_MapEnd;
	out->ClientEvent = LG_ClientEvent;
	out->SimEvents = LG_SimEvents;
	return ZR_OK;
}

/* ------------------------------------------------------------ commands */

static void ZL_Info_f (void)
{
	if (!zl.L)
	{
		Con_Printf ("Lua server context: off (no scripts/server/main.lua in this game)\n");
		return;
	}
	{
		int i, owned = 0;
		for (i = 0; i < MAX_EDICTS; i++)
			if (zl_owned[i] && ZL_Owned (zl_owned[i]))
				owned++;
		Con_Printf ("Lua server context (%s): %u KiB (peak %u, limit %u), %d owned entities\n",
			LUA_RELEASE, (unsigned) (zl.mem >> 10), (unsigned) (zl.mem_peak >> 10), (unsigned) (zl.mem_limit >> 10), owned);
		Con_Printf ("  %d callbacks, %.3f ms total, worst %.3f ms; quota %d instructions/frame\n",
			zl.calls, zl.callback_ms, zl.callback_ms_peak, zl.tick_limit * ZL_HOOKSTEP);
	}
}

/* sandbox / limit checks in a throw-away context */
static int zl_pass, zl_fail;
static void ZL_Expect (const char *what, int ok)
{
	Con_Printf ("  %-54s %s\n", what, ok ? "ok" : "FAILED");
	if (ok) zl_pass++; else zl_fail++;
}

/* run code in a fresh sandbox; returns 1 if it ran without error, and the stop reason */
static int ZL_TryChunk (const char *code, size_t mem, int quota, char *reason, size_t rsize, char *result, size_t ressize)
{
	zlctx_t		c;
	lua_State	*L;
	int		ok;
	memset (&c, 0, sizeof (c));
	L = ZL_NewState (&c, mem);
	if (!L)
		return 0;
	c.tick_limit = quota / ZL_HOOKSTEP;
	ok = luaL_loadbufferx (L, code, strlen (code), "=selftest", "t") == LUA_OK && lua_pcall (L, 0, 1, 0) == LUA_OK;
	if (result)
		q_strlcpy (result, lua_tostring (L, -1) ? lua_tostring (L, -1) : "", ressize);
	if (reason)
		q_strlcpy (reason, c.stop_reason, rsize);
	lua_close (L);
	return ok && !c.stop_reason[0];
}

static void ZL_SelfTest_f (void)
{
	char	reason[96], res[256];
	static const char bytecode[] = "\x1bLua\x54";
	zl_pass = zl_fail = 0;
	Con_Printf ("Lua sandbox self test (%s)\n", LUA_RELEASE);

	ZL_Expect ("plain script runs", ZL_TryChunk ("local t = {} for i = 1, 1000 do t[i] = i * 2 end return #t", 8 << 20, 100000, reason, sizeof reason, res, sizeof res) && !strcmp (res, "1000"));
	ZL_Expect ("endless loop stopped by the quota", !ZL_TryChunk ("while true do end", 8 << 20, 100000, reason, sizeof reason, NULL, 0) && strstr (reason, "quota"));
	ZL_Expect ("pcall cannot swallow the quota", !ZL_TryChunk ("for i = 1, 100 do pcall(function() while true do end end) end return 'survived'", 8 << 20, 100000, reason, sizeof reason, res, sizeof res) && strstr (reason, "quota"));
	ZL_Expect ("coroutines share the quota", !ZL_TryChunk ("local co = coroutine.wrap(function() while true do end end) co()", 8 << 20, 100000, reason, sizeof reason, NULL, 0) && strstr (reason, "quota"));
	ZL_Expect ("memory bomb stopped by the limit", !ZL_TryChunk ("local t = {} local s = string.rep('x', 1024) for i = 1, 1e7 do t[i] = s .. i end", 2 << 20, 100000000, reason, sizeof reason, NULL, 0) && strstr (reason, "memory"));
	ZL_Expect ("big string.rep stopped by the limit", !ZL_TryChunk ("return #string.rep('x', 64 * 1024 * 1024)", 2 << 20, 100000, reason, sizeof reason, NULL, 0) && strstr (reason, "memory"));
	ZL_Expect ("no io / os / debug / package", ZL_TryChunk ("return tostring(io == nil and os == nil and debug == nil and package == nil)", 8 << 20, 100000, NULL, 0, res, sizeof res) && !strcmp (res, "true"));
	ZL_Expect ("no load / loadfile / dofile / string.dump", ZL_TryChunk ("return tostring(load == nil and loadfile == nil and dofile == nil and string.dump == nil)", 8 << 20, 100000, NULL, 0, res, sizeof res) && !strcmp (res, "true"));
	{
		zlctx_t c;
		lua_State *L;
		memset (&c, 0, sizeof (c));
		L = ZL_NewState (&c, 8 << 20);
		ZL_Expect ("precompiled bytecode is refused", luaL_loadbufferx (L, bytecode, sizeof (bytecode) - 1, "=bc", "t") != LUA_OK);
		lua_close (L);
	}
	ZL_Expect ("require cannot leave scripts/server", !ZL_TryChunk ("return require('../../id1/config')", 8 << 20, 100000, NULL, 0, res, sizeof res) && strstr (res, "bad module name"));
	ZL_Expect ("math.random is the engine stream (no randomseed)", ZL_TryChunk ("local r = math.random(1, 6) return tostring(math.randomseed == nil and r >= 1 and r <= 6)", 8 << 20, 100000, NULL, 0, res, sizeof res) && !strcmp (res, "true"));
	{
		static const char order[] = "local t = {} for _, k in ipairs{'door','coin','score','alpha','zeta','mid','x1','x2','x3'} do t[k] = true end local s = '' for k in pairs(t) do s = s .. k .. ',' end return s";
		char res2[256];
		ZL_TryChunk (order, 8 << 20, 100000, NULL, 0, res, sizeof res);
		ZL_TryChunk ("local junk = {} for i = 1, 300 do junk[i] = {} end return 0", 8 << 20, 100000, NULL, 0, res2, sizeof res2);	/* shift the heap */
		ZL_TryChunk (order, 8 << 20, 100000, NULL, 0, res2, sizeof res2);
		ZL_Expect ("string keys iterate in the same order every run", res[0] && !strcmp (res, res2));
	}
	Con_Printf ("Lua sandbox self test: %d passed, %d failed\n", zl_pass, zl_fail);
}

void ZeroLua_Init (void)
{
	Cvar_RegisterVariable (&z_lua_quota);
	Cvar_RegisterVariable (&z_lua_mem);
	Cmd_AddCommand ("z_lua", ZL_Info_f);
	Cmd_AddCommand ("z_lua_selftest", ZL_SelfTest_f);
	Cmd_AddCommand ("z_lua_reload", ZL_Reload_f);
}
