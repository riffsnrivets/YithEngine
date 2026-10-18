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
#include "zero_gameapi.h"
#include "zero.h"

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

/* ==========================================================================
   Client prediction (protocol): a client with zcap bit 2 sends its commands with
   sequence numbers (clc_zmove); the server runs each command once, for that
   command's own time, with the whole player frame (ClientThink, PlayerPreThink,
   movement, touches, PlayerPostThink). Every datagram carries back the last
   command run and the full movement state after it (svc_zero), from which the
   client replays its newer commands.
   ========================================================================== */

cvar_t sv_zpredict = {"sv_zpredict", "1", CVAR_NONE};
cvar_t sv_zpred_jump = {"sv_zpred_jump", "270", CVAR_NONE};	/* what QuakeC's PlayerJump adds */

void SV_CheckVelocity (edict_t *ent);
void SV_Physics_Toss (edict_t *ent);

typedef struct
{
	int		caps;
	qboolean	active;		/* has sent zmoves this epoch */
	byte		epoch;
	unsigned	last;		/* last command run */
	double		budget;		/* ms of movement the client may still send (speed cheat guard) */
	int		moves, dropped;
} zpsv_client_t;

static zpsv_client_t	zpsv[MAX_SCOREBOARD];
static byte		zpsv_epoch;

void Zero_PmoveClientReset (int clientnum)
{
	zpsv_client_t *c;
	if (clientnum < 0 || clientnum >= MAX_SCOREBOARD)
		return;
	c = &zpsv[clientnum];
	c->active = false;
	c->last = 0;
	c->budget = 0;
	c->epoch = ++zpsv_epoch;
}

void Zero_PmoveClientConnect (int clientnum)
{
	if (clientnum >= 0 && clientnum < MAX_SCOREBOARD)
		zpsv[clientnum].caps = 0;
	Zero_PmoveClientReset (clientnum);
}

void Zero_PmoveNewMap (void)
{
	int i;
	for (i = 0; i < MAX_SCOREBOARD; i++)
		Zero_PmoveClientReset (i);
}

void Zero_PmoveClientCaps (int clientnum, int caps)
{
	if (clientnum < 0 || clientnum >= MAX_SCOREBOARD)
		return;
	zpsv[clientnum].caps = caps;
	Zero_PmoveClientReset (clientnum);
}

static qboolean ZPS_Offered (int clientnum)
{
	return (zpsv[clientnum].caps & 2) && sv_zpredict.value && Zero_PmoveActive ();
}

/* the client's own commands drive its movement: the per-frame player code skips it */
qboolean Zero_PmoveClientDriven (int clientnum)
{
	return clientnum >= 0 && clientnum < MAX_SCOREBOARD && zpsv[clientnum].active && ZPS_Offered (clientnum);
}

/* sv_main.c: once per server frame, before the clients' messages are read */
void Zero_PmoveFrame (void)
{
	int i;
	for (i = 0; i < svs.maxclients && i < MAX_SCOREBOARD; i++)
	{
		zpsv[i].budget += host_frametime * 1000.0;
		if (zpsv[i].budget > 250)
			zpsv[i].budget = 250;	/* at most a quarter second of catch-up */
	}
}

/* one command, the whole player frame */
static void ZPS_RunCommand (int clientnum, const zpm_cmd_t *c, int impulse, double vtime)
{
	edict_t		*ent = host_client->edict;
	double		dt, save_ft = host_frametime;
	float		save_qft = pr_global_struct->frametime;
	zpm_state_t	s;
	zpm_params_t	p;

	VectorCopy (c->angles, ent->v.v_angle);
	ent->v.button0 = c->buttons & 1;
	ent->v.button2 = (c->buttons & 2) >> 1;
	if (impulse)
		ent->v.impulse = impulse;
	host_client->cmd.forwardmove = c->forwardmove;
	host_client->cmd.sidemove = c->sidemove;
	host_client->cmd.upmove = c->upmove;

	if (!host_client->spawned || sv.paused || (svs.maxclients == 1 && key_dest != key_game))
		return;

	dt = c->msec / 1000.0;
	Zero_LagCompCommand (ent, vtime);	/* this command's shots see the world as the client did */
	host_frametime = dt;
	pr_global_struct->frametime = dt;
	sv_player = ent;

	/* SV_ClientThink */
	Zero_PmoveFromEdict (ent, &s);
	Zero_PmoveParams (ent, &p);
	zpm_think (&s, c, &p, ZPS_Trace, ZPS_Contents, ent, dt);
	ZPS_ToEdict (ent, &s);

	/* SV_Physics_Client without the think (that one stays on the server clock) */
	pr_global_struct->time = sv.time;
	pr_global_struct->self = EDICT_TO_PROG (ent);
	ZG_Event (ZEV_PLAYER_PRETHINK, ent, NULL);
	if (!ent->free)
	{
		SV_CheckVelocity (ent);
		switch ((int) ent->v.movetype)
		{
		case MOVETYPE_WALK:
		case MOVETYPE_FLY:
		case MOVETYPE_NOCLIP:
			Zero_PmovePhysics (ent, dt);
			break;
		case MOVETYPE_TOSS:
		case MOVETYPE_BOUNCE:
		case MOVETYPE_GIB:
			SV_Physics_Toss (ent);
			break;
		default:
			break;
		}
	}
	if (!ent->free)
	{
		SV_LinkEdict (ent, true);
		ZeroLua_PlayerInput (ent, dt);	/* Lua weapons, if the script took them over */
		pr_global_struct->time = sv.time;
		pr_global_struct->self = EDICT_TO_PROG (ent);
		ZG_Event (ZEV_PLAYER_POSTTHINK, ent, NULL);
	}
	Zero_LagCompCommand (NULL, 0);
	host_frametime = save_ft;
	pr_global_struct->frametime = save_qft;
	zpsv[clientnum].moves++;
}

/* sv_user.c: clc_zmove */
void Zero_PmoveReadMoves (void)
{
	int		clientnum = host_client - svs.clients, n, i, k, impulse;
	zpsv_client_t	*zc = &zpsv[clientnum];
	byte		epoch = MSG_ReadByte ();
	zpm_cmd_t	c;
	unsigned	seq;
	double		vtime;

	host_client->ping_times[host_client->num_pings % NUM_PING_TIMES] = sv.time - MSG_ReadFloat ();
	host_client->num_pings++;
	n = MSG_ReadByte ();
	for (i = 0; i < n && !msg_badread; i++)
	{
		memset (&c, 0, sizeof (c));
		seq = (unsigned) MSG_ReadLong ();
		c.msec = MSG_ReadByte ();
		for (k = 0; k < 3; k++)
			c.angles[k] = MSG_ReadFloat ();
		c.forwardmove = MSG_ReadShort ();
		c.sidemove = MSG_ReadShort ();
		c.upmove = MSG_ReadShort ();
		c.buttons = MSG_ReadByte () & 3;
		impulse = MSG_ReadByte ();
		vtime = MSG_ReadFloat ();
		if (msg_badread || epoch != zc->epoch || !ZPS_Offered (clientnum))
			continue;
		if (zc->active && (int) (seq - zc->last) <= 0)
			continue;		/* already run (the redundant copies) */
		if (!(c.msec >= 1) || c.msec > 100 || !isfinite (c.angles[0]) || !isfinite (c.angles[1]) || !isfinite (c.angles[2]))
		{
			zc->last = seq;
			continue;
		}
		if (c.msec > zc->budget)
		{
			/* faster than real time: run what the clock allows, ack the rest */
			c.msec = (float) floor (zc->budget);
			zc->dropped++;
		}
		zc->active = true;
		zc->last = seq;
		if (c.msec >= 1)
		{
			zc->budget -= c.msec;
			ZPS_RunCommand (clientnum, &c, impulse, vtime);
		}
		if (!host_client->active)
			return;
	}
}

/* sv_user.c: a plain clc_move from this client: back to the old per-frame path */
void Zero_PmoveLegacyMove (void)
{
	int clientnum = host_client - svs.clients;
	if (clientnum >= 0 && clientnum < MAX_SCOREBOARD)
		zpsv[clientnum].active = false;
}

static void ZPS_WriteVec (sizebuf_t *m, const float *v)
{
	MSG_WriteFloat (m, v[0]); MSG_WriteFloat (m, v[1]); MSG_WriteFloat (m, v[2]);
}

/* sv_main.c SV_SendClientDatagram, after the client data */
void Zero_PmoveWriteSnapshot (client_t *client, sizebuf_t *m)
{
	int		clientnum = client - svs.clients;
	zpsv_client_t	*zc;
	zpm_state_t	s;
	zpm_params_t	p;
	union { double d; int i[2]; } t;

	if (clientnum < 0 || clientnum >= MAX_SCOREBOARD || !client->spawned || !ZPS_Offered (clientnum))
		return;
	zc = &zpsv[clientnum];
	Zero_PmoveFromEdict (client->edict, &s);
	Zero_PmoveParams (client->edict, &p);
	s.jump_speed_z = sv_zpred_jump.value;
	MSG_WriteByte (m, svc_zero);
	MSG_WriteByte (m, ZSV_PRED_STATE);
	MSG_WriteByte (m, zc->epoch);
	MSG_WriteLong (m, zc->active ? (int) zc->last : 0);
	MSG_WriteFloat (m, p.gravity); MSG_WriteFloat (m, p.friction); MSG_WriteFloat (m, p.edgefriction);
	MSG_WriteFloat (m, p.stopspeed); MSG_WriteFloat (m, p.maxspeed); MSG_WriteFloat (m, p.accelerate);
	ZPS_WriteVec (m, s.origin); ZPS_WriteVec (m, s.velocity);
	ZPS_WriteVec (m, s.mins); ZPS_WriteVec (m, s.maxs);
	MSG_WriteLong (m, s.flags);
	MSG_WriteByte (m, s.movetype);
	MSG_WriteFloat (m, s.teleport_time);
	MSG_WriteByte (m, (int) s.waterlevel);
	MSG_WriteChar (m, (int) s.watertype);
	MSG_WriteFloat (m, s.jump_speed_z);
	t.d = s.time;
	MSG_WriteLong (m, t.i[0]); MSG_WriteLong (m, t.i[1]);
	ZPS_WriteVec (m, s.oldorigin); ZPS_WriteVec (m, s.movedir); ZPS_WriteVec (m, s.view_ofs);
	ZPS_WriteVec (m, s.body_angles); ZPS_WriteVec (m, s.punchangle);
	MSG_WriteByte (m, s.fixangle);
	MSG_WriteByte (m, s.dead);
	MSG_WriteByte (m, s.solid);
	MSG_WriteShort (m, s.groundent);
}

static void ZPS_Info_f (void)
{
	int i;
	Con_Printf ("sv_zpmove %d, sv_zpredict %d\n", (int) sv_zpmove.value, (int) sv_zpredict.value);
	for (i = 0; i < svs.maxclients && i < MAX_SCOREBOARD; i++)
		if (svs.clients[i].active)
			Con_Printf ("client %d: caps %d, %s, last cmd %u, %d cmds run, %d clipped by the clock\n", i,
				zpsv[i].caps, zpsv[i].active ? "predicting" : "server-driven", zpsv[i].last, zpsv[i].moves, zpsv[i].dropped);
}

void Zero_PmoveInit (void)
{
	Cvar_RegisterVariable (&sv_zpmove);
	Cvar_RegisterVariable (&sv_zpredict);
	Cvar_RegisterVariable (&sv_zpred_jump);
	Cmd_AddCommand ("sv_zpredinfo", ZPS_Info_f);
}
