/*
Zero Engine -- QuakeC game backend behind GameAPI 1.0 (GPL v2 or later)

The legacy path: progs.dat runs exactly as before. The engine call sites still
set the QC globals (self, other, time) the way they always did -- that is part
of the legacy contract -- and this adapter only decides which QC function runs
for each event. Proof that nothing changed: z_svtrace against the 0.4.4 baseline.
*/

#include "quakedef.h"
#include "zero.h"
#include "zero_gameapi.h"

static const zengineapi_t *qc_engine;

static zresult_t QC_Init (zctx_t *ctx)
{
	(void) ctx;
	return ZR_OK;
}

static void QC_Shutdown (zctx_t *ctx)
{
	(void) ctx;
}

static zresult_t QC_MapStart (zctx_t *ctx, const zmapdesc_t *map)
{
	(void) ctx;
	ED_LoadFromFile (map->entities);
	return ZR_OK;
}

static void QC_MapEnd (zctx_t *ctx)
{
	(void) ctx;
}

static zresult_t QC_ClientEvent (zctx_t *ctx, const zclientevent_t *ev)
{
	(void) ctx;
	switch (ev->kind)
	{
	case ZCL_CONNECT:	PR_ExecuteProgram (pr_global_struct->ClientConnect); break;
	case ZCL_PUT_IN_SERVER:	PR_ExecuteProgram (pr_global_struct->PutClientInServer); break;
	case ZCL_DISCONNECT:	PR_ExecuteProgram (pr_global_struct->ClientDisconnect); break;
	case ZCL_KILL:		PR_ExecuteProgram (pr_global_struct->ClientKill); break;
	case ZCL_NEW_PARMS:	PR_ExecuteProgram (pr_global_struct->SetNewParms); break;
	case ZCL_CHANGE_PARMS:	PR_ExecuteProgram (pr_global_struct->SetChangeParms); break;
	default:		return ZR_INVALID;
	}
	return ZR_OK;
}

static zresult_t QC_SimEvents (zctx_t *ctx, const zsimevent_t *ev, uint32_t count)
{
	uint32_t	i;
	edict_t		*e;

	(void) ctx;
	for (i = 0; i < count; i++, ev++)
	{
		switch (ev->kind)
		{
		case ZEV_FRAME_START:		PR_ExecuteProgram (pr_global_struct->StartFrame); continue;
		case ZEV_PLAYER_PRETHINK:	PR_ExecuteProgram (pr_global_struct->PlayerPreThink); continue;
		case ZEV_PLAYER_POSTTHINK:	PR_ExecuteProgram (pr_global_struct->PlayerPostThink); continue;
		}
		/* legacy QC may run the touch of an entity freed earlier in this frame,
		   so this is the generation check only, not "is it alive" */
		e = Zero_EntFromId (ev->ent);
		if (!e)
			return ZR_INVALID;
		switch (ev->kind)
		{
		case ZEV_THINK:		PR_ExecuteProgram (e->v.think); break;
		case ZEV_TOUCH:		PR_ExecuteProgram (e->v.touch); break;
		case ZEV_BLOCKED:	PR_ExecuteProgram (e->v.blocked); break;
		default:		return ZR_INVALID;
		}
	}
	return ZR_OK;
}

zresult_t ZeroQC_GameQuery (const zapirequest_t *req, const zengineapi_t *engine, zgameapi_t *out)
{
	zresult_t r = Zero_CheckEngineTable (req, engine, ZCAP_ENT | ZCAP_TRACE);
	if (r != ZR_OK)
		return r;
	if (!out)
		return ZR_INVALID;
	qc_engine = engine;
	memset (out, 0, sizeof (*out));
	out->h.major = ZAPI_MAJOR;
	out->h.minor = ZAPI_MINOR;
	out->h.struct_size = sizeof (zgameapi_t);
	out->h.capabilities = ZGCAP_LEGACY_QC;
	out->h.abi_tag = ZAPI_ABI_TAG;
	out->Init = QC_Init;
	out->Shutdown = QC_Shutdown;
	out->MapStart = QC_MapStart;
	out->MapEnd = QC_MapEnd;
	out->ClientEvent = QC_ClientEvent;
	out->SimEvents = QC_SimEvents;
	return ZR_OK;
}
