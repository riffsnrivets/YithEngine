/*
Zero Engine -- player movement on the server through zero_pmove (GPL v2 or later)

The client predicts its own movement with zero_pmove. For that to be exact the
server must move the player with the very same code, so this file runs
SV_ClientThink and the walk/fly/noclip part of SV_Physics_Client through
zpm_think / zpm_physics. QuakeC still runs where it always did (PlayerPreThink
between the two, touch functions through the impact / push hooks), so a game
sees no difference; z_svtrace shows the result is bit-identical to the old code.

  sv_zpmove 1   (default) movement through zero_pmove; 0 = the original code
*/

#include "quakedef.h"
#include "zero_pmove.h"

cvar_t sv_zpmove = {"sv_zpmove", "1", CVAR_NONE};
extern cvar_t sv_friction, sv_stopspeed, sv_gravity, sv_maxspeed, sv_accelerate, sv_edgefriction, sv_altnoclip;

void SV_Impact (edict_t *e1, edict_t *e2);

static int ZPS_EntId (edict_t *e)
{
	return (!e || e == sv.edicts) ? -1 : NUM_FOR_EDICT (e);
}

static edict_t *ZPS_Ent (int id)
{
	return id < 0 ? sv.edicts : EDICT_NUM (id);
}

void Zero_PmoveFromEdict (edict_t *e, zpm_state_t *s)
{
	memset (s, 0, sizeof (*s));
	VectorCopy (e->v.origin, s->origin);
	VectorCopy (e->v.velocity, s->velocity);
	VectorCopy (e->v.v_angle, s->angles);
	VectorCopy (e->v.mins, s->mins);
	VectorCopy (e->v.maxs, s->maxs);
	s->flags = (int) e->v.flags;
	s->movetype = (int) e->v.movetype;
	s->teleport_time = e->v.teleport_time;
	s->waterlevel = e->v.waterlevel;
	s->watertype = e->v.watertype;
	s->jump_speed_z = 0;	/* the server jumps in QuakeC (PlayerPreThink) */
	s->time = sv.time;
	VectorCopy (e->v.oldorigin, s->oldorigin);
	VectorCopy (e->v.movedir, s->movedir);
	VectorCopy (e->v.view_ofs, s->view_ofs);
	VectorCopy (e->v.angles, s->body_angles);
	VectorCopy (e->v.punchangle, s->punchangle);
	s->fixangle = (int) e->v.fixangle;
	s->dead = e->v.health <= 0;
	s->solid = (int) e->v.solid;
	s->groundent = ZPS_EntId (PROG_TO_EDICT (e->v.groundentity));
}

static void ZPS_ToEdict (edict_t *e, const zpm_state_t *s)
{
	VectorCopy (s->origin, e->v.origin);
	VectorCopy (s->velocity, e->v.velocity);
	VectorCopy (s->angles, e->v.v_angle);
	e->v.flags = s->flags;
	e->v.teleport_time = s->teleport_time;
	e->v.waterlevel = s->waterlevel;
	e->v.watertype = s->watertype;
	VectorCopy (s->oldorigin, e->v.oldorigin);
	VectorCopy (s->view_ofs, e->v.view_ofs);
	VectorCopy (s->body_angles, e->v.angles);
	VectorCopy (s->punchangle, e->v.punchangle);
	e->v.groundentity = EDICT_TO_PROG (ZPS_Ent (s->groundent));
}

static void ZPS_Trace (void *user, const float start[3], const float mins[3], const float maxs[3], const float end[3], zpm_trace_t *out)
{
	edict_t	*ent = (edict_t *) user;
	vec3_t	a, b, mi, ma;
	trace_t	tr;
	int	type = (!mins[0] && !mins[1] && !mins[2] && !maxs[0] && !maxs[1] && !maxs[2]) ? MOVE_NOMONSTERS : MOVE_NORMAL;
	VectorCopy (start, a); VectorCopy (end, b); VectorCopy (mins, mi); VectorCopy (maxs, ma);
	tr = SV_Move (a, mi, ma, b, type, ent);
	out->fraction = tr.fraction;
	VectorCopy (tr.endpos, out->endpos);
	VectorCopy (tr.plane.normal, out->normal);
	out->startsolid = tr.startsolid;
	out->allsolid = tr.allsolid;
	out->ent = ZPS_EntId (tr.ent);
	out->nonbsp = tr.ent && tr.ent->v.solid != SOLID_BSP;
	out->hit = tr.ent != NULL;
}

static int ZPS_Contents (void *user, const float p[3])
{
	vec3_t v;
	(void) user;
	VectorCopy (p, v);
	return SV_PointContents (v);
}

static int ZPS_Impact (void *user, zpm_state_t *s, const zpm_trace_t *t)
{
	edict_t *ent = (edict_t *) user;
	ZPS_ToEdict (ent, s);
	SV_Impact (ent, ZPS_Ent (t->ent));
	if (ent->free)
		return 1;
	Zero_PmoveFromEdict (ent, s);
	return 0;
}

static void ZPS_Pushed (void *user, zpm_state_t *s)
{
	edict_t *ent = (edict_t *) user;
	ZPS_ToEdict (ent, s);
	SV_LinkEdict (ent, true);
	if (!ent->free)
		Zero_PmoveFromEdict (ent, s);
}

static const zpm_host_t zps_host = { ZPS_Impact, ZPS_Pushed };

void Zero_PmoveParams (edict_t *e, zpm_params_t *p)
{
	eval_t	*val = GetEdictFieldValue (e, "gravity");
	float	g = (val && val->_float) ? val->_float : 1.0f;
	p->gravity = g * sv_gravity.value;
	p->friction = sv_friction.value;
	p->edgefriction = sv_edgefriction.value;
	p->stopspeed = sv_stopspeed.value;
	p->maxspeed = sv_maxspeed.value;
	p->accelerate = sv_accelerate.value;
}

/* the zero_pmove path covers the standard profile only */
qboolean Zero_PmoveActive (void)
{
	return sv_zpmove.value && sv_altnoclip.value;
}

/* SV_ClientThink for sv_player with host_client->cmd */
void Zero_PmoveClientThink (void)
{
	zpm_state_t	s;
	zpm_cmd_t	c;
	zpm_params_t	p;
	edict_t		*e = sv_player;

	memset (&c, 0, sizeof (c));
	c.forwardmove = host_client->cmd.forwardmove;
	c.sidemove = host_client->cmd.sidemove;
	c.upmove = host_client->cmd.upmove;
	VectorCopy (e->v.v_angle, c.angles);
	c.buttons = (e->v.button0 ? 1 : 0) | (e->v.button2 ? 2 : 0);
	c.msec = (float) (host_frametime * 1000.0);
	Zero_PmoveFromEdict (e, &s);
	Zero_PmoveParams (e, &p);
	zpm_think (&s, &c, &p, ZPS_Trace, ZPS_Contents, e, host_frametime);
	ZPS_ToEdict (e, &s);
}

/* the movement part of SV_Physics_Client (after PreThink, CheckVelocity, RunThink) */
void Zero_PmovePhysics (edict_t *ent, double dt)
{
	zpm_state_t	s;
	zpm_params_t	p;
	Zero_PmoveFromEdict (ent, &s);
	Zero_PmoveParams (ent, &p);
	zpm_physics (&s, &p, ZPS_Trace, ZPS_Contents, ent, dt, &zps_host);
	if (!ent->free)
		ZPS_ToEdict (ent, &s);
}

void Zero_PmoveInit (void)
{
	Cvar_RegisterVariable (&sv_zpmove);
}
