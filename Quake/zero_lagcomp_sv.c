/*
Zero Engine -- lag compensation on the server (GPL v2 or later)

A predicting client sees the other players and monsters where they were when the
last update reached it, interpolated: some tens to hundreds of milliseconds in the
past. When such a player fires, the server moves the possible targets back to the
time the shooter was looking at (the client sends it with each command), runs the
shot's trace, works out the hit box on the past pose, and puts everything back
before any damage is applied. Core: zero_lagcomp.c (history, interpolation,
broadphase, restore).

Only the shooter's own instant traces during his command (PF_traceline from the
weapon code, self == shooter, monsters not ignored) are compensated; AI sight,
projectiles, explosions and everything else see the present.

  sv_unlag 1          compensate (0 = off)
  sv_maxunlag 0.2     at most this far back (seconds)
  sv_unlaginfo        statistics
*/

#include "quakedef.h"
#include "zero.h"
#include "zero_lagcomp.h"
#include "zero_gameapi.h"

cvar_t sv_unlag = {"sv_unlag", "1", CVAR_NONE};
cvar_t sv_maxunlag = {"sv_maxunlag", "0.2", CVAR_NONE};
cvar_t sv_unlagdbg = {"sv_unlagdbg", "0", CVAR_NONE};

qboolean Zero_SkelSvSeqInfo (edict_t *e, const char **name, int *index, double *time, double *duration, qboolean *done);
void Zero_SkelSvOverride (edict_t *e, int frame, double seq_time);
void Zero_SkelSvOverrideClear (edict_t *e);
int Zero_SkelSvHitRay (edict_t *e, const float start[3], const float dir[3], const char **part, float point[3]);

static void		*zlcsv_mem;
static zlc_t		*zlcsv;
static int		zlcsv_ents;
static zentity_t	zlcsv_id[ZLC_MAX_ENTS];	/* who each slot's history belongs to */
static float		zlcsv_last[ZLC_MAX_ENTS][3];

/* the command being run: whose shots are compensated, to which time */
static edict_t		*zlcsv_shooter;
static double		zlcsv_target;

/* the hit worked out on the past pose, for the damage event that follows */
typedef struct
{
	double		time;
	float		endpos[3], point[3], dir[3];
	int		group;
	char		part[32];
} zlcsv_hit_t;
static zlcsv_hit_t	zlcsv_hits[ZLC_MAX_ENTS];

static int		st_shots, st_moved, st_hits_changed;
static double		st_back_sum, st_back_max;

static qboolean ZLS_Eligible (edict_t *e)
{
	if (e->free || !e->v.modelindex)
		return false;
	if ((int) e->v.solid != SOLID_SLIDEBOX && (int) e->v.solid != SOLID_BBOX)
		return false;
	return ((int) e->v.flags & (FL_MONSTER | FL_CLIENT)) || e->v.takedamage == DAMAGE_AIM;
}

static void ZLS_Read (edict_t *e, zlc_record_t *r)
{
	const char	*name;
	int		index;
	double		t = 0, dur;
	qboolean	done;
	memset (r, 0, sizeof (*r));
	VectorCopy (e->v.origin, r->origin);
	VectorCopy (e->v.angles, r->angles);
	VectorCopy (e->v.mins, r->mins);
	VectorCopy (e->v.maxs, r->maxs);
	r->frame = (int) e->v.frame;
	if (Zero_SkelSvSeqInfo (e, &name, &index, &t, &dur, &done))
		r->seq_time = t;
}

static int ZLS_ReadFn (void *user, int ent, zlc_record_t *out)
{
	edict_t *e;
	(void) user;
	if (ent <= 0 || ent >= sv.num_edicts)
		return 0;
	e = EDICT_NUM (ent);
	if (!ZLS_Eligible (e))
		return 0;
	ZLS_Read (e, out);
	return 1;
}

/* into the past: position and pose only, no touches, no thinks */
static void ZLS_Move (void *user, int ent, const zlc_record_t *r)
{
	edict_t *e = EDICT_NUM (ent);
	(void) user;
	VectorCopy (r->origin, e->v.origin);
	VectorCopy (r->angles, e->v.angles);
	VectorCopy (r->mins, e->v.mins);
	VectorCopy (r->maxs, e->v.maxs);
	Zero_SkelSvOverride (e, r->frame, r->seq_time);
	SV_LinkEdict (e, false);
	st_moved++;
}

static void ZLS_Restore (void *user, int ent, const zlc_record_t *r)
{
	edict_t *e = EDICT_NUM (ent);
	(void) user;
	VectorCopy (r->origin, e->v.origin);
	VectorCopy (r->angles, e->v.angles);
	VectorCopy (r->mins, e->v.mins);
	VectorCopy (r->maxs, e->v.maxs);
	Zero_SkelSvOverrideClear (e);
	SV_LinkEdict (e, false);
}

void Zero_LagCompNewMap (void)
{
	int n = q_min (ZLC_MAX_ENTS, sv.max_edicts);
	if (!zlcsv_mem || n != zlcsv_ents)
	{
		size_t size = zlc_size (n);
		free (zlcsv_mem);
		zlcsv_mem = malloc (size);
		zlcsv = zlcsv_mem ? zlc_init (zlcsv_mem, size, n) : NULL;
		zlcsv_ents = zlcsv ? n : 0;
		if (zlcsv)
			zlc_set_reader (zlcsv, ZLS_ReadFn);
	}
	else
		zlc_reset (zlcsv);
	memset (zlcsv_id, 0, sizeof (zlcsv_id));
	memset (zlcsv_hits, 0, sizeof (zlcsv_hits));
	zlcsv_shooter = NULL;
}

/* host.c: after the world has moved, the state the clients are about to be sent */
void Zero_LagCompRecord (void)
{
	int		i;
	edict_t		*e;
	zlc_record_t	r;
	if (!zlcsv || !sv_unlag.value)
		return;
	for (i = 1; i < sv.num_edicts && i < zlcsv_ents; i++)
	{
		e = EDICT_NUM (i);
		if (!ZLS_Eligible (e))
		{
			if (zlcsv_id[i])
			{
				zlc_forget (zlcsv, i);
				zlcsv_id[i] = 0;
			}
			continue;
		}
		if (zlcsv_id[i] != Zero_EntId (e))
		{
			zlc_forget (zlcsv, i);	/* a new entity in a reused slot */
			zlcsv_id[i] = Zero_EntId (e);
			VectorCopy (e->v.origin, zlcsv_last[i]);
		}
		ZLS_Read (e, &r);
		{
			vec3_t d;
			VectorSubtract (r.origin, zlcsv_last[i], d);
			if (VectorLength (d) > 128)
				r.flags |= ZLC_F_TELEPORTED;	/* a teleport, not a move: do not slide between */
		}
		VectorCopy (r.origin, zlcsv_last[i]);
		zlc_record (zlcsv, sv.time, i, &r);
	}
}

/* zero_pmove_sv.c: around one command of a predicting client */
void Zero_LagCompCommand (edict_t *shooter, double view_time)
{
	if (!shooter)
	{
		zlcsv_shooter = NULL;
		return;
	}
	zlcsv_shooter = shooter;
	zlcsv_target = zlc_target_time (view_time, 0, 0, sv_maxunlag.value, sv.time);
}

/* pr_cmds.c PF_traceline: the shooter's own trace, against the past */
trace_t Zero_LagCompTrace (vec3_t v1, vec3_t v2, int nomonsters, edict_t *passent)
{
	int		moved[ZLC_MAX_ENTS], n;
	trace_t		tr;
	float		dir[3];

	if (!zlcsv || !sv_unlag.value || nomonsters || !zlcsv_shooter || passent != zlcsv_shooter
	 || zlcsv_target >= sv.time || zlcsv_shooter->free)
		return SV_Move (v1, vec3_origin, vec3_origin, v2, nomonsters, passent);

	n = zlc_rewind (zlcsv, zlcsv_target, v1, v2, NUM_FOR_EDICT (zlcsv_shooter), ZLS_Move, NULL, moved, ZLC_MAX_ENTS);
	st_shots++;
	st_back_sum += sv.time - zlcsv_target;
	if (sv.time - zlcsv_target > st_back_max)
		st_back_max = sv.time - zlcsv_target;
	tr = SV_Move (v1, vec3_origin, vec3_origin, v2, nomonsters, passent);
	if (sv_unlagdbg.value)
	{
		int i;
		for (i = 0; i < n; i++)
		{
			edict_t *e = EDICT_NUM (moved[i]);
			Con_Printf ("unlag t %.3f back %.0f ms: ent %d at %.1f %.1f %.1f, hit %d\n", sv.time, (sv.time - zlcsv_target) * 1000,
				moved[i], e->v.origin[0], e->v.origin[1], e->v.origin[2], tr.ent == e);
		}
		if (!n)
		{
			int k;
			zlc_record_t r;
			Con_Printf ("unlag t %.3f back %.0f ms: nothing near the shot\n", sv.time, (sv.time - zlcsv_target) * 1000);
			for (k = 1; k < zlcsv_ents && k < sv.num_edicts; k++)
				if (sv_unlagdbg.value > 1 && zlc_state_at (zlcsv, k, zlcsv_target, &r))
					Con_Printf ("   target %.3f ent %d past %.1f %.1f %.1f\n", zlcsv_target, k, r.origin[0], r.origin[1], r.origin[2]);
		}
	}

	/* the hit box, on the pose the shooter saw */
	if (n > 0 && tr.ent && tr.ent != sv.edicts)
	{
		int ent = NUM_FOR_EDICT (tr.ent);
		if (ent > 0 && ent < zlcsv_ents)
		{
			zlcsv_hit_t	*h = &zlcsv_hits[ent];
			const char	*part = "";
			VectorSubtract (v2, v1, dir);
			VectorNormalize (dir);
			h->time = sv.time;
			VectorCopy (tr.endpos, h->endpos);
			VectorCopy (dir, h->dir);
			h->group = Zero_SkelSvHitRay (tr.ent, v1, dir, &part, h->point);
			if (!h->group)
				VectorCopy (tr.endpos, h->point);
			q_strlcpy (h->part, part, sizeof (h->part));
		}
	}
	if (n > 0)
		zlc_restore (zlcsv, ZLS_Restore, NULL, moved, n);
	return tr;
}

/* zero_game_lua.c: the hit the last compensated shot made on this entity, if this is it */
qboolean Zero_LagCompHit (edict_t *e, const float endpos[3], int *group, const char **part, float point[3], float dir[3])
{
	int		ent = NUM_FOR_EDICT (e);
	zlcsv_hit_t	*h;
	if (ent <= 0 || ent >= zlcsv_ents)
		return false;
	h = &zlcsv_hits[ent];
	if (h->time != sv.time || h->endpos[0] != endpos[0] || h->endpos[1] != endpos[1] || h->endpos[2] != endpos[2])
		return false;
	*group = h->group;
	*part = h->part;
	VectorCopy (h->point, point);
	VectorCopy (h->dir, dir);
	return true;
}

static void ZLS_Info_f (void)
{
	Con_Printf ("lag compensation: %s, max %.0f ms back, history %d slots\n",
		sv_unlag.value ? "on" : "off", sv_maxunlag.value * 1000, zlcsv_ents);
	Con_Printf ("  %d shots compensated, mean %.0f ms back, most %.0f ms, %d targets moved\n",
		st_shots, st_shots ? st_back_sum / st_shots * 1000 : 0.0, st_back_max * 1000, st_moved);
	if (Cmd_Argc () > 1)
	{
		int i;
		zlc_record_t r;
		for (i = 1; i < sv.num_edicts && i < zlcsv_ents; i++)
		{
			edict_t *e = EDICT_NUM (i);
			if (e->free)
				continue;
			if (ZLS_Eligible (e) || e->v.takedamage)
				Con_Printf ("  %d %s: eligible %d, history %d, solid %d takedamage %.0f\n", i, PR_GetString (e->v.classname),
					ZLS_Eligible (e), zlc_state_at (zlcsv, i, sv.time, &r), (int) e->v.solid, e->v.takedamage);
		}
	}
}

void Zero_LagCompInit (void)
{
	Cvar_RegisterVariable (&sv_unlag);
	Cvar_RegisterVariable (&sv_maxunlag);
	Cvar_RegisterVariable (&sv_unlagdbg);
	Cmd_AddCommand ("sv_unlaginfo", ZLS_Info_f);
	(void) st_hits_changed;
}
