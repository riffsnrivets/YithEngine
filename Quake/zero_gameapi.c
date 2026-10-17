/*
Zero Engine -- game/engine boundary, engine side (GPL v2 or later)

Owns the EngineAPI table, the entity id generations, version negotiation and
the active GameAPI (zg_game). See zero_gameapi.h.

  z_gameapi            show the negotiated backend and API versions
  z_gameapi_selftest   negotiation + entity id checks (step 2 acceptance list)
*/

#include "quakedef.h"
#include "zero.h"
#include "zero_gameapi.h"

struct zctx_s
{
	int		role;		/* 0 = server game */
	uint32_t	rng[4];		/* per-context random streams */
};

static zctx_t		zg_server_ctx;
zctx_t			*zg_sv_ctx = &zg_server_ctx;
static zgameapi_t	zg_active;
const zgameapi_t	*zg_game = &zg_active;
static const char	*zg_backend = "none";

/* ------------------------------------------------------------ entity ids */

static uint32_t	zg_gen[MAX_EDICTS];

/* a new generation every time an edict slot is (re)used, so ids held from a
   previous occupant no longer resolve. Freed-but-not-reused slots keep their id:
   legacy QC may still touch an entity freed earlier in the same frame. */
void Zero_EntBump (edict_t *e)
{
	int n = NUM_FOR_EDICT (e);
	if (++zg_gen[n] == 0)
		zg_gen[n] = 1;
}

zentity_t Zero_EntId (edict_t *e)
{
	int n = NUM_FOR_EDICT (e);
	return ((zentity_t) zg_gen[n] << 32) | (uint32_t) (n + 1);	/* +1: 0 means "none" */
}

edict_t *Zero_EntFromId (zentity_t id)
{
	uint32_t n = (uint32_t) id;
	/* no sv.active test: spawn functions may already touch triggers while the map loads */
	if (!n || !sv.edicts || n > (uint32_t) sv.num_edicts)
		return NULL;
	n--;
	if (zg_gen[n] != (uint32_t) (id >> 32))
		return NULL;
	return EDICT_NUM (n);
}

/* live entity for EngineAPI calls: right generation and not freed */
static edict_t *ZG_Live (zentity_t id)
{
	edict_t *e = Zero_EntFromId (id);
	return (e && !e->free) ? e : NULL;
}

static void ZG_NewMapGenerations (void)
{
	int i;
	for (i = 0; i < MAX_EDICTS; i++)
		if (++zg_gen[i] == 0)
			zg_gen[i] = 1;
}

/* ------------------------------------------------------------ EngineAPI */

static void ZE_Log (zctx_t *ctx, uint32_t level, const char *msg)
{
	(void) ctx;
	if (level == 0)
		Con_Printf ("%s", msg);
	else
		Con_DPrintf ("%s", msg);
}

static zresult_t ZE_Random (zctx_t *ctx, uint32_t stream, uint32_t *out)
{
	uint32_t *s;
	if (!ctx || !out)
		return ZR_INVALID;
	if (stream >= 4)
		return ZR_LIMIT;
	s = &ctx->rng[stream];
	*s = *s * 1664525u + 1013904223u;	/* recordable: state lives in the context */
	*out = *s;
	return ZR_OK;
}

static zresult_t ZE_Spawn (zctx_t *ctx, zentity_t *out)
{
	edict_t *e;
	if (!ctx || !out || ctx->role != 0)
		return ZR_DENIED;
	if (!sv.active)
		return ZR_INVALID;
	if (sv.num_edicts >= sv.max_edicts)
	{
		/* ED_Alloc would Host_Error; a game asking for too much gets LIMIT instead */
		int i;
		for (i = svs.maxclients + 1; i < sv.num_edicts; i++)
			if (EDICT_NUM (i)->free)
				break;
		if (i == sv.num_edicts)
			return ZR_LIMIT;
	}
	e = ED_Alloc ();
	*out = Zero_EntId (e);
	return ZR_OK;
}

static zresult_t ZE_Destroy (zctx_t *ctx, zentity_t id)
{
	edict_t *e;
	if (!ctx || ctx->role != 0)
		return ZR_DENIED;
	e = ZG_Live (id);
	if (!e)
		return ZR_INVALID;
	if (NUM_FOR_EDICT (e) <= svs.maxclients)
		return ZR_DENIED;	/* world and player slots belong to the engine */
	ED_Free (e);
	return ZR_OK;
}

static zresult_t ZE_ReadEntity (zctx_t *ctx, zentity_t id, zentitystate_t *out)
{
	edict_t *e = ZG_Live (id);
	if (!ctx || !out)
		return ZR_INVALID;
	if (!e)
		return ZR_INVALID;
	VectorCopy (e->v.origin, out->origin);
	VectorCopy (e->v.angles, out->angles);
	VectorCopy (e->v.velocity, out->velocity);
	VectorCopy (e->v.mins, out->mins);
	VectorCopy (e->v.maxs, out->maxs);
	out->health = e->v.health;
	out->frame = e->v.frame;
	out->skin = e->v.skin;
	out->effects = e->v.effects;
	out->modelindex = (int32_t) e->v.modelindex;
	out->solid = (int32_t) e->v.solid;
	out->movetype = (int32_t) e->v.movetype;
	out->flags = (int32_t) e->v.flags;
	return ZR_OK;
}

static zresult_t ZE_WriteEntity (zctx_t *ctx, zentity_t id, const zentitystate_t *in)
{
	edict_t *e = ZG_Live (id);
	if (!ctx || !in)
		return ZR_INVALID;
	if (ctx->role != 0)
		return ZR_DENIED;	/* only the server game writes */
	if (!e)
		return ZR_INVALID;
	if (in->modelindex < 0 || in->modelindex >= MAX_MODELS || (in->modelindex && !sv.model_precache[in->modelindex]))
		return ZR_INVALID;
	VectorCopy (in->origin, e->v.origin);
	VectorCopy (in->angles, e->v.angles);
	VectorCopy (in->velocity, e->v.velocity);
	VectorCopy (in->mins, e->v.mins);
	VectorCopy (in->maxs, e->v.maxs);
	VectorSubtract (e->v.maxs, e->v.mins, e->v.size);
	e->v.health = in->health;
	e->v.frame = in->frame;
	e->v.skin = in->skin;
	e->v.effects = in->effects;
	e->v.modelindex = in->modelindex;
	e->v.solid = in->solid;
	e->v.movetype = in->movetype;
	e->v.flags = in->flags;
	SV_LinkEdict (e, false);
	return ZR_OK;
}

static zresult_t ZE_Trace (zctx_t *ctx, const ztracequery_t *q, zhit_t *out)
{
	trace_t		tr;
	edict_t		*ignore;
	vec3_t		start, end, mins, maxs;
	if (!ctx || !q || !out || !sv.active)
		return ZR_INVALID;
	ignore = q->ignore ? ZG_Live (q->ignore) : sv.edicts;
	if (!ignore)
		return ZR_INVALID;
	VectorCopy (q->start, start);
	VectorCopy (q->end, end);
	VectorCopy (q->mins, mins);
	VectorCopy (q->maxs, maxs);
	tr = SV_Move (start, mins, maxs, end, q->type, ignore);
	out->fraction = tr.fraction;
	VectorCopy (tr.endpos, out->endpos);
	VectorCopy (tr.plane.normal, out->normal);
	out->allsolid = tr.allsolid;
	out->startsolid = tr.startsolid;
	out->inwater = tr.inwater;
	out->inopen = tr.inopen;
	out->ent = tr.ent ? Zero_EntId (tr.ent) : 0;
	return ZR_OK;
}

/* server-side skeleton queries arrive with SDK step 6; not offered yet */
static zresult_t ZE_SkelLookup (zctx_t *ctx, zentity_t ent, uint32_t kind, const char *name, uint32_t *out)
{
	(void) ctx; (void) ent; (void) kind; (void) name; (void) out;
	return ZR_UNSUPPORTED;
}

static zresult_t ZE_Attachment (zctx_t *ctx, zentity_t ent, uint32_t id, ztransform_t *out)
{
	(void) ctx; (void) ent; (void) id; (void) out;
	return ZR_UNSUPPORTED;
}

static const zengineapi_t zg_engine =
{
	{ ZAPI_MAJOR, ZAPI_MINOR, sizeof (zengineapi_t), ZCAP_ENT | ZCAP_TRACE | ZCAP_RANDOM, ZAPI_ABI_TAG },
	ZE_Log, ZE_Random, ZE_Spawn, ZE_Destroy, ZE_ReadEntity, ZE_WriteEntity, ZE_Trace,
	ZE_SkelLookup, ZE_Attachment
};

/* ------------------------------------------------------------ negotiation */

/* The engine side of the version rules: run the backend's query, then check
   what it returned before anything of it is used. */
zresult_t Zero_GameNegotiate (zgamequery_t query, const zapirequest_t *req, zgameapi_t *out)
{
	zgameapi_t	tmp;
	zresult_t	r;

	if (!query || !req || !out)
		return ZR_INVALID;
	memset (&tmp, 0, sizeof (tmp));
	r = query (req, &zg_engine, &tmp);
	if (r != ZR_OK)
		return r;
	if (tmp.h.major != ZAPI_MAJOR || tmp.h.abi_tag != ZAPI_ABI_TAG)
		return ZR_UNSUPPORTED;
	if (tmp.h.struct_size < sizeof (zgameapi_t))	/* 1.0 needs every 1.0 entry */
		return ZR_UNSUPPORTED;
	if ((tmp.h.capabilities & req->required_game_caps) != req->required_game_caps)
		return ZR_UNSUPPORTED;
	if (!tmp.Init || !tmp.Shutdown || !tmp.MapStart || !tmp.MapEnd || !tmp.ClientEvent || !tmp.SimEvents)
		return ZR_INVALID;
	*out = tmp;
	return ZR_OK;
}

/* what the engine asks of the legacy path */
static void ZG_DefaultRequest (zapirequest_t *req)
{
	memset (req, 0, sizeof (*req));
	req->h = zg_engine.h;
	req->required_game_caps = ZGCAP_LEGACY_QC;
}

/* a backend's own check of the engine table it was handed (used by every backend) */
zresult_t Zero_CheckEngineTable (const zapirequest_t *req, const zengineapi_t *engine, uint32_t needed_caps)
{
	if (!req || !engine)
		return ZR_INVALID;
	if (req->h.major != ZAPI_MAJOR || engine->h.major != ZAPI_MAJOR)
		return ZR_UNSUPPORTED;
	if (req->h.abi_tag != ZAPI_ABI_TAG || engine->h.abi_tag != ZAPI_ABI_TAG)
		return ZR_UNSUPPORTED;
	if (engine->h.struct_size < sizeof (zengineapi_t))
		return ZR_UNSUPPORTED;
	if ((engine->h.capabilities & req->h.capabilities & needed_caps) != needed_caps)
		return ZR_UNSUPPORTED;
	return ZR_OK;
}

/* called by SV_SpawnServer in place of ED_LoadFromFile */
void Zero_GameMapStart (const char *name, const char *entities)
{
	zmapdesc_t map;
	ZG_NewMapGenerations ();
	map.name = name;
	map.entities = entities;
	zg_game->MapStart (zg_sv_ctx, &map);
}

/* ------------------------------------------------------------ commands */

static void ZG_Info_f (void)
{
	Con_Printf ("game backend: %s\n", zg_backend);
	Con_Printf ("EngineAPI %d.%d (%u bytes, caps 0x%x), GameAPI %d.%d (%u bytes, caps 0x%x), abi 0x%08x\n",
		zg_engine.h.major, zg_engine.h.minor, zg_engine.h.struct_size, zg_engine.h.capabilities,
		zg_active.h.major, zg_active.h.minor, zg_active.h.struct_size, zg_active.h.capabilities,
		zg_engine.h.abi_tag);
}

static int zg_pass, zg_fail;
static void ZG_Expect (const char *what, int ok)
{
	Con_Printf ("  %-52s %s\n", what, ok ? "ok" : "FAILED");
	if (ok) zg_pass++; else zg_fail++;
}

/* a backend that claims whatever the test says, to check the engine's guard */
static zapi_header_t zg_fake_header;
static zresult_t ZG_FakeQuery (const zapirequest_t *req, const zengineapi_t *engine, zgameapi_t *out)
{
	zresult_t r = ZeroQC_GameQuery (req, engine, out);
	if (r == ZR_OK)
		out->h = zg_fake_header;
	return r;
}

static void ZG_SelfTest_f (void)
{
	zapirequest_t	req;
	zgameapi_t	api;
	zentity_t	a, b;
	zentitystate_t	st;
	zhit_t		hit;
	ztracequery_t	q;
	uint32_t	r1, r2;
	edict_t		*e;

	zg_pass = zg_fail = 0;
	Con_Printf ("GameAPI self test\n");

	ZG_DefaultRequest (&req);
	ZG_Expect ("legacy QC backend negotiates", Zero_GameNegotiate (ZeroQC_GameQuery, &req, &api) == ZR_OK);

	req.h.major = ZAPI_MAJOR + 1;
	ZG_Expect ("engine offering another major is refused by backend", Zero_GameNegotiate (ZeroQC_GameQuery, &req, &api) == ZR_UNSUPPORTED);
	ZG_DefaultRequest (&req);
	req.h.abi_tag ^= 0x100;
	ZG_Expect ("wrong ABI tag is refused by backend", Zero_GameNegotiate (ZeroQC_GameQuery, &req, &api) == ZR_UNSUPPORTED);

	ZG_DefaultRequest (&req);
	zg_fake_header = zg_active.h;
	zg_fake_header.major = 2;
	ZG_Expect ("backend reporting major 2 is refused by engine", Zero_GameNegotiate (ZG_FakeQuery, &req, &api) == ZR_UNSUPPORTED);
	zg_fake_header = zg_active.h;
	zg_fake_header.abi_tag ^= 1;
	ZG_Expect ("backend with another ABI is refused by engine", Zero_GameNegotiate (ZG_FakeQuery, &req, &api) == ZR_UNSUPPORTED);
	zg_fake_header = zg_active.h;
	zg_fake_header.struct_size = 8;
	ZG_Expect ("truncated GameAPI table is refused", Zero_GameNegotiate (ZG_FakeQuery, &req, &api) == ZR_UNSUPPORTED);
	zg_fake_header = zg_active.h;
	zg_fake_header.minor = 7;
	zg_fake_header.struct_size = sizeof (zgameapi_t) + 64;
	ZG_Expect ("newer minor with a longer table is accepted", Zero_GameNegotiate (ZG_FakeQuery, &req, &api) == ZR_OK);
	ZG_DefaultRequest (&req);
	req.required_game_caps |= 1u << 30;
	ZG_Expect ("missing required game capability is refused", Zero_GameNegotiate (ZeroQC_GameQuery, &req, &api) == ZR_UNSUPPORTED);
	ZG_DefaultRequest (&req);
	req.h.capabilities &= ~ZCAP_ENT;
	ZG_Expect ("engine without a capability the backend needs", Zero_GameNegotiate (ZeroQC_GameQuery, &req, &api) == ZR_UNSUPPORTED);

	ZG_Expect ("server skeleton queries report UNSUPPORTED", zg_engine.SkelLookup (zg_sv_ctx, 0, 0, "idle", &r1) == ZR_UNSUPPORTED);
	ZG_Expect ("random stream is recordable", zg_engine.Random (zg_sv_ctx, 1, &r1) == ZR_OK && zg_engine.Random (zg_sv_ctx, 1, &r2) == ZR_OK && r1 != r2);
	ZG_Expect ("random stream out of range gives LIMIT", zg_engine.Random (zg_sv_ctx, 9, &r1) == ZR_LIMIT);

	if (!sv.active)
	{
		Con_Printf ("  (start a map for the entity checks)\n");
	}
	else
	{
		ZG_Expect ("spawn entity", zg_engine.Spawn (zg_sv_ctx, &a) == ZR_OK);
		ZG_Expect ("read fresh entity", zg_engine.ReadEntity (zg_sv_ctx, a, &st) == ZR_OK);
		VectorCopy (sv.edicts[0].v.origin, st.origin);
		st.origin[2] += 4096;
		ZG_Expect ("write entity", zg_engine.WriteEntity (zg_sv_ctx, a, &st) == ZR_OK);
		st.modelindex = 9999;
		ZG_Expect ("write with bad model index is rejected", zg_engine.WriteEntity (zg_sv_ctx, a, &st) == ZR_INVALID);
		ZG_Expect ("destroy entity", zg_engine.Destroy (zg_sv_ctx, a) == ZR_OK);
		ZG_Expect ("freed entity id no longer reads", zg_engine.ReadEntity (zg_sv_ctx, a, &st) == ZR_INVALID);
		e = Zero_EntFromId (a);
		if (e)
			e->freetime = 0;	/* let ED_Alloc reuse the slot right away */
		ZG_Expect ("spawn again", zg_engine.Spawn (zg_sv_ctx, &b) == ZR_OK);
		ZG_Expect ("slot reused with a new generation", (uint32_t) a == (uint32_t) b && a != b);
		ZG_Expect ("stale id is rejected after reuse", zg_engine.ReadEntity (zg_sv_ctx, a, &st) == ZR_INVALID && zg_engine.Destroy (zg_sv_ctx, a) == ZR_INVALID);
		ZG_Expect ("new id still works", zg_engine.ReadEntity (zg_sv_ctx, b, &st) == ZR_OK);
		zg_engine.Destroy (zg_sv_ctx, b);
		ZG_Expect ("world entity cannot be destroyed", zg_engine.Destroy (zg_sv_ctx, Zero_EntId (sv.edicts)) == ZR_DENIED);
		ZG_Expect ("forged id (index past the end) is rejected", zg_engine.ReadEntity (zg_sv_ctx, ((zentity_t) 1 << 32) | 31999u, &st) == ZR_INVALID);
		memset (&q, 0, sizeof (q));
		VectorCopy (sv_player ? sv_player->v.origin : vec3_origin, q.start);
		VectorCopy (q.start, q.end);
		q.end[2] -= 4096;
		ZG_Expect ("trace down hits the floor", zg_engine.Trace (zg_sv_ctx, &q, &hit) == ZR_OK && hit.fraction < 1.0f);
	}
	Con_Printf ("GameAPI self test: %d passed, %d failed\n", zg_pass, zg_fail);
}

/* ------------------------------------------------------------ init */

void Zero_GameAPI_Init (void)
{
	zapirequest_t	req;
	zgameapi_t	api;

	ZG_DefaultRequest (&req);
	if (Zero_GameNegotiate (ZeroQC_GameQuery, &req, &api) != ZR_OK)
		Sys_Error ("Zero: the QuakeC game backend failed API negotiation");
	zg_active = api;
	zg_backend = "legacy-qc (progs.dat)";
	zg_active.Init (zg_sv_ctx);
	zg_server_ctx.rng[0] = 1; zg_server_ctx.rng[1] = 2; zg_server_ctx.rng[2] = 3; zg_server_ctx.rng[3] = 4;

	Cmd_AddCommand ("z_gameapi", ZG_Info_f);
	Cmd_AddCommand ("z_gameapi_selftest", ZG_SelfTest_f);
}
