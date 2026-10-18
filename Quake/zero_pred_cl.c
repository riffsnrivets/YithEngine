/*
Zero Engine -- client side movement prediction (GPL v2 or later)

The client moves its own player with zero_pmove, the same code the server uses
(zero_pmove_sv.c), so a key press shows on screen in the same frame instead of
one round trip later. Commands go out with sequence numbers (clc_zmove, last
three each packet against loss); the server answers with the last command it ran
and the full movement state after it (svc_zero), and the client replays its newer
commands from there (zero_pred). Small differences are smoothed out over 0.1 s.

Collision on the client: the world and the brush entities (doors, lifts) at
their latest server position. Monsters and players are not predicted against;
walking into one is corrected by the server.

  cl_zpredict 1     predict (offered to servers that support it)
  cl_zlag <ms>      test: hold every message from the server this long (simulated ping)
  cl_zpredinfo      prediction statistics
*/

#include "quakedef.h"
#include "zero.h"
#include "zero_pred.h"

int SV_HullPointContents (hull_t *hull, int num, vec3_t p);

cvar_t cl_zpredict = {"cl_zpredict", "1", CVAR_ARCHIVE};
cvar_t cl_zlag = {"cl_zlag", "0", CVAR_NONE};
cvar_t cl_zpreddbg = {"cl_zpreddbg", "0", CVAR_NONE};
cvar_t cl_zcmdrate = {"cl_zcmdrate", "125", CVAR_ARCHIVE};

extern kbutton_t	in_jump, in_attack;
extern int		in_impulse;

typedef struct
{
	unsigned	seq;
	zpm_cmd_t	cmd;
	int		impulse;
	float		vtime;		/* server time of the world on screen (lag compensation) */
} zcl_sent_t;

static struct
{
	qboolean	server;		/* this map's server sends svc_zero */
	byte		epoch;
	double		last_snapshot;
	zpred_t		pred;
	zpm_params_t	params;
	double		msec_acc;
	zcl_sent_t	sent[4];	/* the last commands, resent against loss */
	float		predicted_at[ZPRED_CMDS][3];	/* predicted origin after each command, for the error statistic */
	unsigned	predicted_seq[ZPRED_CMDS];
	/* statistics */
	int		snapshots, cmds, errors_exact, errors_small, errors_big;
	double		err_sum, err_max;
} zcl;

void Zero_ClPredReset (void)
{
	memset (&zcl, 0, sizeof (zcl));
}

int Zero_ClPredCaps (void)
{
	return 1 | (cl_zpredict.value ? 2 : 0);
}

static qboolean ZCL_Active (void)
{
	return zcl.server && cl_zpredict.value && !cls.demoplayback && cls.signon == SIGNONS
		&& realtime - zcl.last_snapshot < 1.0;
}

/* ---- collision against what the client knows ---- */

static hull_t *ZCL_Hull (qmodel_t *model, const vec3_t mins, const vec3_t maxs, const vec3_t origin, vec3_t offset)
{
	vec3_t	size;
	hull_t	*hull;
	VectorSubtract (maxs, mins, size);
	if (size[0] < 3)
		hull = &model->hulls[0];
	else if (size[0] <= 32)
		hull = &model->hulls[1];
	else
		hull = &model->hulls[2];
	VectorSubtract (hull->clip_mins, mins, offset);
	VectorAdd (offset, origin, offset);
	return hull;
}

static trace_t ZCL_ClipModel (qmodel_t *model, const vec3_t origin, vec3_t start, vec3_t mins, vec3_t maxs, vec3_t end)
{
	trace_t	trace;
	vec3_t	offset, start_l, end_l;
	hull_t	*hull;
	memset (&trace, 0, sizeof (trace));
	trace.fraction = 1;
	trace.allsolid = true;
	VectorCopy (end, trace.endpos);
	hull = ZCL_Hull (model, mins, maxs, origin, offset);
	VectorSubtract (start, offset, start_l);
	VectorSubtract (end, offset, end_l);
	SV_RecursiveHullCheck (hull, hull->firstclipnode, 0, 1, start_l, end_l, &trace);
	if (trace.fraction != 1)
		VectorAdd (trace.endpos, offset, trace.endpos);
	return trace;
}

static double zcl_trace_time;
extern cvar_t cl_zpreddbg;	/* server time the collision world is placed at */

/* a brush entity's position at server time t: the last update, moved on by its
   speed between the last two updates (lifts, doors), at most 0.3 s ahead */
static void ZCL_BrushVelocity (entity_t *e, vec3_t vel)
{
	double dt = cl.mtime[0] - cl.mtime[1];
	if (e->msgtime != cl.mtime[0] || !(dt > 0.001) || dt > 0.25)
	{
		vel[0] = vel[1] = vel[2] = 0;
		return;
	}
	VectorSubtract (e->msg_origins[0], e->msg_origins[1], vel);
	VectorScale (vel, (float) (1.0 / dt), vel);
	if (VectorLength (vel) > 2000)
		vel[0] = vel[1] = vel[2] = 0;	/* a jump, not a move */
}

static void ZCL_BrushOrigin (entity_t *e, vec3_t org)
{
	vec3_t	vel;
	double	ahead = zcl_trace_time - cl.mtime[0];
	ZCL_BrushVelocity (e, vel);
	if (ahead < 0) ahead = 0;
	if (ahead > 0.3) ahead = 0.3;
	VectorMA (e->msg_origins[0], (float) ahead, vel, org);
}

/* zero_pred premove: the server's pushers carry a player standing on them */
static void ZCL_PreMove (void *user, zpm_state_t *s, const zpm_cmd_t *c)
{
	(void) user;
	zcl_trace_time = s->time + c->msec / 1000.0;	/* the lift has moved by the end of this command */
	if ((s->flags & ZPM_FL_ONGROUND) && s->groundent > 0 && s->groundent < cl.num_entities)
	{
		entity_t	*e = &cl_entities[s->groundent];
		vec3_t		vel;
		if (e->model && e->model->type == mod_brush && e->model->name[0] == '*')
		{
			ZCL_BrushVelocity (e, vel);
			VectorMA (s->origin, c->msec / 1000.0f, vel, s->origin);
			if (cl_zpreddbg.value > 1)
				Con_Printf ("carry t %.3f z %.2f vz %.1f\n", s->time, s->origin[2], vel[2]);
		}
	}
}

static void ZCL_Trace (void *user, const float start_[3], const float mins_[3], const float maxs_[3], const float end_[3], zpm_trace_t *out)
{
	vec3_t	start, end, mins, maxs, boxmins, boxmaxs;
	trace_t	best, tr;
	int	i, k, best_ent = -1;
	vec3_t	zero = {0, 0, 0};
	(void) user;

	VectorCopy (start_, start); VectorCopy (end_, end); VectorCopy (mins_, mins); VectorCopy (maxs_, maxs);
	best = ZCL_ClipModel (cl.worldmodel, zero, start, mins, maxs, end);
	for (k = 0; k < 3; k++)
	{
		if (end[k] > start[k]) { boxmins[k] = start[k] + mins[k] - 1; boxmaxs[k] = end[k] + maxs[k] + 1; }
		else { boxmins[k] = end[k] + mins[k] - 1; boxmaxs[k] = start[k] + maxs[k] + 1; }
	}
	/* brush entities: doors, lifts, ... at their latest server position */
	for (i = 1; i < cl.num_entities && !best.allsolid; i++)
	{
		entity_t	*e = &cl_entities[i];
		qmodel_t	*m = e->model;
		vec3_t		amin, amax, org;
		if (!m || m->type != mod_brush || m->name[0] != '*' || i == cl.viewentity || e->msgtime != cl.mtime[0])
			continue;
		ZCL_BrushOrigin (e, org);
		VectorAdd (org, m->mins, amin);
		VectorAdd (org, m->maxs, amax);
		if (boxmins[0] > amax[0] || boxmins[1] > amax[1] || boxmins[2] > amax[2]
		 || boxmaxs[0] < amin[0] || boxmaxs[1] < amin[1] || boxmaxs[2] < amin[2])
			continue;
		tr = ZCL_ClipModel (m, org, start, mins, maxs, end);
		if (tr.allsolid || tr.startsolid || tr.fraction < best.fraction)
		{
			qboolean was = best.startsolid;
			best = tr;
			if (was)
				best.startsolid = true;
			best_ent = i;
		}
		else if (tr.startsolid)
			best.startsolid = true;
	}
	out->fraction = best.fraction;
	VectorCopy (best.endpos, out->endpos);
	VectorCopy (best.plane.normal, out->normal);
	out->startsolid = best.startsolid;
	out->allsolid = best.allsolid;
	out->ent = best_ent;
	out->nonbsp = 0;
	out->hit = best.fraction < 1 || best.startsolid;
}

static int ZCL_Contents (void *user, const float p_[3])
{
	vec3_t	p;
	int	cont;
	(void) user;
	VectorCopy (p_, p);
	cont = SV_HullPointContents (&cl.worldmodel->hulls[0], 0, p);
	if (cont <= CONTENTS_CURRENT_0 && cont >= CONTENTS_CURRENT_DOWN)
		cont = CONTENTS_WATER;
	return cont;
}

/* ---- network ---- */

static void ZCL_ReadVec (float *v)
{
	v[0] = MSG_ReadFloat (); v[1] = MSG_ReadFloat (); v[2] = MSG_ReadFloat ();
}

qboolean Zero_ClPredParse (int subtype)
{
	zpm_state_t	s;
	zpm_params_t	p;
	byte		epoch;
	unsigned	ack;
	union { double d; int i[2]; } t;

	if (subtype != ZSV_PRED_STATE)
		return false;
	epoch = MSG_ReadByte ();
	ack = (unsigned) MSG_ReadLong ();
	p.gravity = MSG_ReadFloat (); p.friction = MSG_ReadFloat (); p.edgefriction = MSG_ReadFloat ();
	p.stopspeed = MSG_ReadFloat (); p.maxspeed = MSG_ReadFloat (); p.accelerate = MSG_ReadFloat ();
	memset (&s, 0, sizeof (s));
	ZCL_ReadVec (s.origin); ZCL_ReadVec (s.velocity);
	ZCL_ReadVec (s.mins); ZCL_ReadVec (s.maxs);
	s.flags = MSG_ReadLong ();
	s.movetype = MSG_ReadByte ();
	s.teleport_time = MSG_ReadFloat ();
	s.waterlevel = MSG_ReadByte ();
	s.watertype = MSG_ReadChar ();
	s.jump_speed_z = MSG_ReadFloat ();
	t.i[0] = MSG_ReadLong (); t.i[1] = MSG_ReadLong ();
	s.time = t.d;
	ZCL_ReadVec (s.oldorigin); ZCL_ReadVec (s.movedir); ZCL_ReadVec (s.view_ofs);
	ZCL_ReadVec (s.body_angles); ZCL_ReadVec (s.punchangle);
	s.fixangle = MSG_ReadByte ();
	s.dead = MSG_ReadByte ();
	s.solid = MSG_ReadByte ();
	s.groundent = MSG_ReadShort ();
	if (msg_badread)
		return false;
	if (cls.demoplayback)
		return true;

	if (!zcl.server || epoch != zcl.epoch)
	{
		/* new map or new connection: start the command count again */
		zpred_init (&zcl.pred);
		zcl.pred.premove = ZCL_PreMove;
		memset (zcl.sent, 0, sizeof (zcl.sent));
		memset (zcl.predicted_seq, 0, sizeof (zcl.predicted_seq));
		zcl.server = true;
		zcl.epoch = epoch;
		ack = 0;
	}
	zcl.params = p;
	zcl.last_snapshot = realtime;
	zcl.snapshots++;

	/* how far off was the prediction for this command? */
	if (ack && zcl.predicted_seq[ack & (ZPRED_CMDS - 1)] == ack && ack != zcl.pred.ack)
	{
		float	*o = zcl.predicted_at[ack & (ZPRED_CMDS - 1)];
		vec3_t	d;
		double	e;
		VectorSubtract (s.origin, o, d);
		e = VectorLength (d);
		zcl.err_sum += e;
		if (e > zcl.err_max)
			zcl.err_max = e;
		if (e >= 32)
			zcl.errors_big++;
		else if (e > 0.01)
			zcl.errors_small++;
		if (e > 0.01 && cl_zpreddbg.value)
		{
			vec3_t gv = {0, 0, 0};
			if (s.groundent > 0 && s.groundent < cl.num_entities)
				ZCL_BrushVelocity (&cl_entities[s.groundent], gv);
			Con_Printf ("zpred miss %u: %.2f units (server %.2f %.2f %.2f vel z %.1f flags %d ground %d gvz %.1f pred z %.2f)\n", ack, e,
				s.origin[0], s.origin[1], s.origin[2], s.velocity[2], s.flags, s.groundent, gv[2], o[2]);
		}
		else
			zcl.errors_exact++;
	}
	zpred_ack (&zcl.pred, ack, &s);
	return true;
}

/* cl_input.c CL_SendMove: true = sent as sequenced commands */
qboolean Zero_ClPredSendMove (const usercmd_t *cmd)
{
	sizebuf_t	buf;
	byte		data[256];
	zpm_cmd_t	c;
	zpm_state_t	st;
	int		msec, i, k, n, impulse;
	unsigned	seq;

	if (!ZCL_Active ())
	{
		zcl.msec_acc = 0;
		return false;
	}
	zcl.msec_acc += host_frametime * 1000.0;
	if (zcl.msec_acc > 100)
		zcl.msec_acc = 100;	/* a hitch: the server would not take more anyway */
	msec = (int) zcl.msec_acc;
	/* at most cl_zcmdrate commands a second: a 300 fps client does not flood the
	   server, and the unanswered commands stay few; frames in between are drawn
	   with the remainder extrapolated (Zero_ClPredApply) */
	if (msec < (int) CLAMP (1, 1000.0f / q_max (1.0f, cl_zcmdrate.value), 50))
		return true;
	zcl.msec_acc -= msec;

	cl.cmd = *cmd;
	memset (&c, 0, sizeof (c));
	c.msec = msec;
	VectorCopy (cl.viewangles, c.angles);
	c.forwardmove = (float) (short) (int) cmd->forwardmove;	/* exactly what the server reads */
	c.sidemove = (float) (short) (int) cmd->sidemove;
	c.upmove = (float) (short) (int) cmd->upmove;
	if (in_attack.state & 3)
		c.buttons |= 1;
	in_attack.state &= ~2;
	if (in_jump.state & 3)
		c.buttons |= 2;
	in_jump.state &= ~2;
	impulse = in_impulse;
	in_impulse = 0;

	if (++cl.movemessages <= 2)
		return true;		/* leftover input from the last level */

	seq = zpred_push_cmd (&zcl.pred, &c);
	memmove (&zcl.sent[0], &zcl.sent[1], sizeof (zcl.sent[0]) * 3);
	zcl.sent[3].seq = seq;
	zcl.sent[3].cmd = c;
	zcl.sent[3].impulse = impulse;
	zcl.sent[3].vtime = (float) cl.time;
	if (cl_zpreddbg.value >= 3 && (c.buttons & 1))
	{
		int i;
		for (i = 1; i < cl.num_entities; i++)
			if (cl_entities[i].model && cl_entities[i].model->type == mod_skel && cl_entities[i].msgtime == cl.mtime[0])
				Con_Printf ("fire vtime %.3f: ent %d drawn at %.1f %.1f %.1f\n", cl.time, i,
					cl_entities[i].origin[0], cl_entities[i].origin[1], cl_entities[i].origin[2]);
	}
	zcl.cmds++;

	/* predicted position after this command, for the error statistic */
	zpred_predict (&zcl.pred, &zcl.params, ZCL_Trace, ZCL_Contents, NULL, &st);
	VectorCopy (st.origin, zcl.predicted_at[seq & (ZPRED_CMDS - 1)]);
	zcl.predicted_seq[seq & (ZPRED_CMDS - 1)] = seq;

	buf.maxsize = sizeof (data);
	buf.cursize = 0;
	buf.data = data;
	buf.allowoverflow = false;
	buf.overflowed = false;
	MSG_WriteByte (&buf, clc_zmove);
	MSG_WriteByte (&buf, zcl.epoch);
	MSG_WriteFloat (&buf, cl.mtime[0]);
	for (n = 0, i = 1; i < 4; i++)
		if (zcl.sent[i].seq)
			n++;
	MSG_WriteByte (&buf, n);
	for (i = 1; i < 4; i++)
	{
		zcl_sent_t *s = &zcl.sent[i];
		if (!s->seq)
			continue;
		MSG_WriteLong (&buf, (int) s->seq);
		MSG_WriteByte (&buf, (int) s->cmd.msec);
		for (k = 0; k < 3; k++)
			MSG_WriteFloat (&buf, s->cmd.angles[k]);
		MSG_WriteShort (&buf, (int) s->cmd.forwardmove);
		MSG_WriteShort (&buf, (int) s->cmd.sidemove);
		MSG_WriteShort (&buf, (int) s->cmd.upmove);
		MSG_WriteByte (&buf, s->cmd.buttons);
		MSG_WriteByte (&buf, s->impulse);
		MSG_WriteFloat (&buf, s->vtime);
	}
	if (NET_SendUnreliableMessage (cls.netcon, &buf) == -1)
	{
		Con_Printf ("CL_SendMove: lost server connection\n");
		CL_Disconnect ();
	}
	return true;
}

/* cl_main.c CL_RelinkEntities: draw ourselves where the prediction says */
void Zero_ClPredApply (void)
{
	zpm_state_t	st;
	entity_t	*ent;
	float		o[3];

	if (!ZCL_Active () || !zcl.pred.have_server || cl.viewentity <= 0 || cl.viewentity >= cl.num_entities)
		return;
	zpred_predict (&zcl.pred, &zcl.params, ZCL_Trace, ZCL_Contents, NULL, &st);
	if (zcl.pred.disabled)
		return;		/* too many commands without an answer: show the server's position */
	zpred_smoothed_origin (&zcl.pred, realtime, o);
	/* the part of a command not sent yet (cl_zcmdrate): drawn ahead, not kept */
	if (zcl.msec_acc >= 1 && zcl.sent[3].seq)
	{
		zpm_state_t	x = st;
		zpm_cmd_t	c = zcl.sent[3].cmd;
		int		k;
		c.msec = (float) zcl.msec_acc;
		VectorCopy (cl.viewangles, c.angles);
		ZCL_PreMove (NULL, &x, &c);
		zpm_move (&x, &c, &zcl.params, ZCL_Trace, ZCL_Contents, NULL);
		for (k = 0; k < 3; k++)
			o[k] += x.origin[k] - st.origin[k];
		st.velocity[0] = x.velocity[0]; st.velocity[1] = x.velocity[1]; st.velocity[2] = x.velocity[2];
	}
	ent = &cl_entities[cl.viewentity];
	VectorCopy (o, ent->origin);
	VectorCopy (st.velocity, cl.velocity);
	cl.onground = (st.flags & ZPM_FL_ONGROUND) != 0;
	if (cl_zpreddbg.value)
		Con_Printf ("zpred %.4f ft %.4f org %.2f %.2f %.2f ack %u pend %u off %.2f\n", realtime, host_frametime, o[0], o[1], o[2],
			zcl.pred.ack, zcl.pred.latest - zcl.pred.ack, VectorLength (zcl.pred.offset));
}

/* ---- cl_zlag: hold server messages (simulated round trip) ---- */

typedef struct
{
	double	t;
	int	r, size;
	byte	*data;
} zlag_msg_t;

#define ZLAG_MAX 1024
static zlag_msg_t	zlag[ZLAG_MAX];
static int		zlag_head, zlag_count;

int Zero_ClLagGetMessage (void)
{
	int		r;
	zlag_msg_t	*m;

	if (!(cl_zlag.value > 0) && !zlag_count)
		return NET_GetMessage (cls.netcon);
	/* take in everything that has arrived */
	while (zlag_count < ZLAG_MAX)
	{
		r = NET_GetMessage (cls.netcon);
		if (r == -1)
			return -1;
		if (r != 1 && r != 2)
			break;
		m = &zlag[(zlag_head + zlag_count) % ZLAG_MAX];
		m->t = realtime;
		m->r = r;
		m->size = net_message.cursize;
		m->data = (byte *) malloc (m->size);
		memcpy (m->data, net_message.data, m->size);
		zlag_count++;
	}
	if (!zlag_count)
		return 0;
	m = &zlag[zlag_head];
	if (realtime - m->t < cl_zlag.value / 1000.0)
		return 0;
	SZ_Clear (&net_message);
	SZ_Write (&net_message, m->data, m->size);
	free (m->data);
	r = m->r;
	zlag_head = (zlag_head + 1) % ZLAG_MAX;
	zlag_count--;
	return r;
}

static void ZCL_Info_f (void)
{
	int n = zcl.errors_small + zcl.errors_big;
	Con_Printf ("client prediction: %s (cl_zpredict %d, server %s, cl_zlag %d ms)\n",
		ZCL_Active () ? "ON" : "off", (int) cl_zpredict.value, zcl.server ? "offers it" : "does not offer it", (int) cl_zlag.value);
	Con_Printf ("  %d commands sent, %d snapshots, last ack %u, %u pending%s\n", zcl.cmds, zcl.snapshots,
		zcl.pred.ack, zcl.pred.latest - zcl.pred.ack, zcl.pred.disabled ? " (too many: prediction paused)" : "");
	Con_Printf ("  checked %d: %d exact, %d small (smoothed), %d big (snapped); mean miss %.3f, worst %.2f units\n",
		n + zcl.errors_exact, zcl.errors_exact, zcl.errors_small, zcl.errors_big, n ? zcl.err_sum / n : 0.0, zcl.err_max);
}

static void ZCL_InfoReset_f (void)
{
	zcl.errors_exact = zcl.errors_small = zcl.errors_big = 0;
	zcl.err_sum = zcl.err_max = 0;
	zcl.cmds = zcl.snapshots = 0;
}

void Zero_ClPredInit (void)
{
	Cvar_RegisterVariable (&cl_zpredict);
	Cvar_RegisterVariable (&cl_zlag);
	Cvar_RegisterVariable (&cl_zpreddbg);
	Cvar_RegisterVariable (&cl_zcmdrate);
	Cmd_AddCommand ("cl_zpredinfo", ZCL_Info_f);
	Cmd_AddCommand ("cl_zpredreset", ZCL_InfoReset_f);
}
