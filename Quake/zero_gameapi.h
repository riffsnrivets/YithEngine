/*
Zero Engine -- game/engine boundary, API 1.0 (GPL v2 or later)

SDK step 2 (team\SDK_TASARIM_chatgpt.md). The server no longer calls QuakeC
directly: every place where the engine hands control to game code goes through
a GameAPI table, and game code reaches the engine through an EngineAPI table.
The first (and for now only) backend is the QuakeC adapter (zero_game_qc.c),
which must reproduce the legacy game exactly -- checked with z_svtrace.

Rules (from the design):
  - every table starts with zapi_header_t; major must match, minor may be
    newer (fields are only appended), struct_size bounds what may be read,
    required capability bits must all be present, abi_tag must match;
  - entities are handed out as zentity_t: (generation << 32) | edict index.
    A freed and reused edict gets a new generation, so a stale id is
    rejected with ZR_INVALID instead of silently hitting the new entity;
  - no engine struct (edict_t, model_t ...) crosses the boundary.
*/

#ifndef ZERO_GAMEAPI_H
#define ZERO_GAMEAPI_H

#include <stdint.h>

#define ZAPI_MAJOR	1
#define ZAPI_MINOR	2	/* 1.1: Precache .. WriteString appended; 1.2: SoundAt */

/* platform / pointer width / layout check; bump if a struct layout changes */
#define ZAPI_ABI_TAG	(0x5A000000u | (uint32_t)(sizeof (void *) << 8) | (uint32_t)sizeof (float))

typedef enum
{
	ZR_OK = 0,
	ZR_INVALID,
	ZR_DENIED,
	ZR_LIMIT,
	ZR_UNSUPPORTED
} zresult_t;

typedef uint64_t zentity_t;	/* 0 = none */
typedef struct zctx_s zctx_t;	/* opaque, engine-owned: role + rights */

typedef struct
{
	uint16_t	major, minor;
	uint32_t	struct_size;
	uint32_t	capabilities;
	uint32_t	abi_tag;
} zapi_header_t;

/* EngineAPI capability bits */
#define ZCAP_ENT	(1u << 0)	/* spawn / destroy / read / write entities */
#define ZCAP_TRACE	(1u << 1)
#define ZCAP_RANDOM	(1u << 2)
#define ZCAP_SKEL	(1u << 3)	/* SkelLookup / Attachment */
#define ZCAP_MEDIA	(1u << 4)	/* 1.1: precache / setmodel / sound / centerprint */
#define ZCAP_ALL	(ZCAP_ENT | ZCAP_TRACE | ZCAP_RANDOM | ZCAP_SKEL | ZCAP_MEDIA)

/* GameAPI capability bits */
#define ZGCAP_LEGACY_QC	(1u << 0)	/* runs progs.dat, uses the QC globals */

typedef struct
{
	float		origin[3], angles[3], velocity[3];
	float		mins[3], maxs[3];
	float		health, frame, skin, effects;
	int32_t		modelindex, solid, movetype, flags;
} zentitystate_t;

typedef struct
{
	float		start[3], end[3], mins[3], maxs[3];
	int32_t		type;		/* MOVE_NORMAL / MOVE_NOMONSTERS / MOVE_MISSILE */
	zentity_t	ignore;
} ztracequery_t;

typedef struct
{
	float		fraction, endpos[3], normal[3];
	int32_t		allsolid, startsolid, inwater, inopen;
	zentity_t	ent;
} zhit_t;

typedef struct
{
	float		origin[3], forward[3], right[3], up[3];
} ztransform_t;

enum { ZSKEL_KIND_SEQUENCE, ZSKEL_KIND_ATTACHMENT, ZSKEL_KIND_HITBOX };

typedef struct
{
	zapi_header_t	h;
	void		(*Log) (zctx_t *ctx, uint32_t level, const char *msg);
	zresult_t	(*Random) (zctx_t *ctx, uint32_t stream, uint32_t *out);
	zresult_t	(*Spawn) (zctx_t *ctx, zentity_t *out);
	zresult_t	(*Destroy) (zctx_t *ctx, zentity_t ent);
	zresult_t	(*ReadEntity) (zctx_t *ctx, zentity_t ent, zentitystate_t *out);
	zresult_t	(*WriteEntity) (zctx_t *ctx, zentity_t ent, const zentitystate_t *in);
	zresult_t	(*Trace) (zctx_t *ctx, const ztracequery_t *q, zhit_t *out);
	zresult_t	(*SkelLookup) (zctx_t *ctx, zentity_t ent, uint32_t kind, const char *name, uint32_t *out);
	zresult_t	(*Attachment) (zctx_t *ctx, zentity_t ent, uint32_t id, ztransform_t *out);
	/* ---- 1.1 (appended; check h.struct_size before use) ---- */
	zresult_t	(*Precache) (zctx_t *ctx, uint32_t kind, const char *name);	/* ZPRE_*, map load only */
	zresult_t	(*SetModel) (zctx_t *ctx, zentity_t ent, const char *name);
	zresult_t	(*SetSize) (zctx_t *ctx, zentity_t ent, const float mins[3], const float maxs[3]);
	zresult_t	(*Sound) (zctx_t *ctx, zentity_t ent, int32_t channel, const char *sample, float volume, float attenuation);
	zresult_t	(*CenterPrint) (zctx_t *ctx, zentity_t player, const char *text);
	zresult_t	(*Time) (zctx_t *ctx, double *out);
	zresult_t	(*ListPlayers) (zctx_t *ctx, zentity_t *out, uint32_t capacity, uint32_t *count);
	zresult_t	(*Schedule) (zctx_t *ctx, zentity_t ent, double nextthink);	/* <= 0 cancels */
	zresult_t	(*SetHandlers) (zctx_t *ctx, zentity_t ent, uint32_t zh_flags);	/* which events the entity wants */
	zresult_t	(*ReadString) (zctx_t *ctx, zentity_t ent, uint32_t field, char *buf, uint32_t size);
	zresult_t	(*WriteString) (zctx_t *ctx, zentity_t ent, uint32_t field, const char *text);
	zresult_t	(*Find) (zctx_t *ctx, uint32_t field, const char *value, zentity_t after, zentity_t *out);	/* next live entity whose string field equals value; *out = 0 at the end */
	/* ---- 1.2 (appended; check h.struct_size before use) ---- */
	zresult_t	(*SoundAt) (zctx_t *ctx, const float origin[3], const char *sample, float volume, float attenuation);	/* from a point, not an entity */
} zengineapi_t;

enum { ZPRE_MODEL, ZPRE_SOUND };
enum { ZSTR_CLASSNAME, ZSTR_TARGETNAME, ZSTR_TARGET, ZSTR_MODEL, ZSTR_NETNAME, ZSTR_MESSAGE, ZSTR_NUM };
/* QC function fields of script-owned entities hold markers above every real
   function index; the interpreter hands such calls to the owner (pr_exec.c) */
#define ZQC_MARK_BASE	0x40000000
enum { ZQC_MARK_TOUCH = 1, ZQC_MARK_BLOCKED, ZQC_MARK_PAIN, ZQC_MARK_DIE, ZQC_MARK_USE };
void Zero_QCMarkerCall (int func);
/* QuakeC's PutClientInServer (function index, 0 = none): the Lua game hears of every (re)spawn */
extern int zqc_spawn_fn;
void Zero_QCPlayerSpawned (void);
#define ZH_TOUCH	(1u << 0)
#define ZH_BLOCKED	(1u << 1)

/* events the engine hands to the game, in the exact legacy order */
typedef enum
{
	ZEV_THINK,		/* ent */
	ZEV_TOUCH,		/* ent touches other */
	ZEV_BLOCKED,		/* pusher ent blocked by other */
	ZEV_PLAYER_PRETHINK,
	ZEV_PLAYER_POSTTHINK,
	ZEV_FRAME_START,	/* once per server frame, before physics */
	ZEV_NUM
} zeventkind_t;

typedef struct
{
	uint32_t	kind;
	zentity_t	ent, other;
} zsimevent_t;

typedef enum
{
	ZCL_CONNECT,		/* ClientConnect */
	ZCL_PUT_IN_SERVER,	/* PutClientInServer */
	ZCL_DISCONNECT,		/* ClientDisconnect */
	ZCL_KILL,		/* "kill" console command */
	ZCL_NEW_PARMS,		/* SetNewParms */
	ZCL_CHANGE_PARMS	/* SetChangeParms (level change) */
} zclientkind_t;

typedef struct
{
	uint32_t	kind;
	zentity_t	player;
} zclientevent_t;

typedef struct
{
	const char	*name;		/* map name */
	const char	*entities;	/* entity lump text */
} zmapdesc_t;

typedef struct
{
	zapi_header_t	h;
	zresult_t	(*Init) (zctx_t *ctx);
	void		(*Shutdown) (zctx_t *ctx);
	zresult_t	(*MapStart) (zctx_t *ctx, const zmapdesc_t *map);	/* spawns the map entities */
	void		(*MapEnd) (zctx_t *ctx);
	zresult_t	(*ClientEvent) (zctx_t *ctx, const zclientevent_t *ev);
	zresult_t	(*SimEvents) (zctx_t *ctx, const zsimevent_t *ev, uint32_t count);
} zgameapi_t;

#define ZGCAP_LUA	(1u << 1)	/* Lua server scripts (scripts/server/main.lua) */

/* the request a backend sees in its GameQuery */
typedef struct
{
	zapi_header_t	h;			/* what the engine offers */
	uint32_t	required_game_caps;	/* what the engine needs from the game */
} zapirequest_t;

typedef zresult_t (*zgamequery_t) (const zapirequest_t *req, const zengineapi_t *engine, zgameapi_t *out);

/* ---- engine side (zero_gameapi.c) ---- */
struct edict_s;
extern const zgameapi_t	*zg_game;
extern zctx_t		*zg_sv_ctx;

zresult_t	Zero_GameNegotiate (zgamequery_t query, const zapirequest_t *req, zgameapi_t *out);
void		Zero_GameAPI_Init (void);
zentity_t	Zero_EntId (struct edict_s *e);
struct edict_s	*Zero_EntFromId (zentity_t id);	/* NULL if stale / invalid */
void		Zero_EntBump (struct edict_s *e);	/* called by ED_Alloc when a slot is (re)used */
zresult_t	Zero_CheckEngineTable (const zapirequest_t *req, const zengineapi_t *engine, uint32_t needed_caps);
void		Zero_GameMapStart (const char *name, const char *entities);

/* one-event fast path used by the server physics */
static inline void ZG_Event (uint32_t kind, struct edict_s *e, struct edict_s *other)
{
	zsimevent_t ev;
	ev.kind = kind;
	ev.ent = e ? Zero_EntId (e) : 0;
	ev.other = other ? Zero_EntId (other) : 0;
	zg_game->SimEvents (zg_sv_ctx, &ev, 1);
}

static inline void ZG_Client (uint32_t kind, struct edict_s *player)
{
	zclientevent_t ev;
	ev.kind = kind;
	ev.player = player ? Zero_EntId (player) : 0;
	zg_game->ClientEvent (zg_sv_ctx, &ev);
}

/* QC backend entry point (zero_game_qc.c) */
zresult_t ZeroQC_GameQuery (const zapirequest_t *req, const zengineapi_t *engine, zgameapi_t *out);
/* Lua + QuakeC backend (zero_game_lua.c): QC game, Lua-owned entities and rules on top */
zresult_t ZeroLua_GameQuery (const zapirequest_t *req, const zengineapi_t *engine, zgameapi_t *out);
void Zero_GameMapEnd (void);
void Zero_GameAfterLoad (const char *savename);
void Zero_GameSetSessionSeed (uint32_t seed);
void Zero_GameRngGet (uint32_t out[4]);
void Zero_GameRngSet (const uint32_t in[4]);
void ZeroLua_AfterLoad (const char *savename);
void ZeroLua_Save (const char *savename);
void ZeroLua_SetLoading (int loading);
void ZeroLua_SavePrepare (void);		/* runs game.save(); ZeroLua_Save writes the result */
void ZeroLua_NewGame (void);			/* "map": nothing is carried over */
void ZeroLua_LevelChange (const char *nextmap);	/* "changelevel", before the old level goes */
int  ZeroLua_OwnsEdict (struct edict_s *e);
void ZeroLua_ClientCaps (int clientnum, int caps);
void ZeroLua_Init (void);
void ZeroLua_ResetQuota (void);

#endif
