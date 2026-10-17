/*
Zero Engine -- rigid-body props on the server (GPL v2 or later)

Glue between zero_phys (the solver) and the server: the world is the BSP
(point traces through hull 0 and brush entities), every prop is an ordinary
edict whose origin and angles are written from its body after each step, so
props reach clients, demos and save files like any other entity.

  z_phystest [count] [model]   drop props in front of you (default 6 barrels)
  z_physboom [force]           blast at the point you look at
  z_physclear                  remove all props
  z_physinfo                   bodies, awake, step cost
  z_phys 0/1                   physics on/off (off = props freeze)

Lua (server): engine.phys_box(id [, mass [, half]]), engine.phys_sphere(id, r [, mass]),
engine.phys_impulse(id, impulse [, at]), engine.phys_blast(origin, radius, force),
engine.phys_remove(id) -- see zero_game_lua.c.
*/

#include "quakedef.h"
#include "zero.h"
#include "zero_gameapi.h"
#include "zero_phys.h"

#define ZPS_MAXBODIES	128
#define ZPS_MAXJOINTS	128
#define ZPS_STEP	(1.0f / 60.0f)

static cvar_t	z_phys = {"z_phys", "1", CVAR_ARCHIVE};

static zphys_world_t	*zps_world;
static void		*zps_mem;
static double		zps_accum;
static double		zps_ms, zps_ms_peak;
static int		zps_steps;

typedef struct
{
	zentity_t	ent;		/* 0 = slot unused */
	int		body;
	float		offset[3];	/* body centre in model space (bsp boxes have their origin at a corner) */
	qboolean	brush;		/* bsp models take pitch the other way round */
} zprop_t;

static zprop_t	zps_props[ZPS_MAXBODIES];

/* ------------------------------------------------------------ world */

static void ZPS_Trace (void *user, const float start[3], const float end[3], zphys_hit_t *out)
{
	trace_t	tr;
	vec3_t	s, e;
	(void) user;
	VectorCopy (start, s);
	VectorCopy (end, e);
	tr = SV_Move (s, vec3_origin, vec3_origin, e, MOVE_NOMONSTERS, sv.edicts);
	out->fraction = tr.fraction;
	VectorCopy (tr.endpos, out->endpos);
	VectorCopy (tr.plane.normal, out->normal);
	out->startsolid = tr.startsolid;
	out->allsolid = tr.allsolid;
}

static qboolean ZPS_Ensure (void)
{
	size_t sz;
	if (zps_world)
		return true;
	sz = zphys_world_size (ZPS_MAXBODIES, ZPS_MAXJOINTS);
	zps_mem = malloc (sz);
	if (!zps_mem)
		return false;
	zps_world = zphys_world_init (zps_mem, sz, ZPS_MAXBODIES, ZPS_MAXJOINTS);
	zphys_set_world (zps_world, ZPS_Trace, NULL, NULL);
	return zps_world != NULL;
}

/* new map, or a save loaded: bodies belong to the old entities */
void Zero_PhysReset (void)
{
	if (zps_mem)
	{
		free (zps_mem);
		zps_mem = NULL;
		zps_world = NULL;
	}
	memset (zps_props, 0, sizeof (zps_props));
	zps_accum = 0;
}

/* ------------------------------------------------------------ angles */

static void ZPS_QuatToAngles (const float q[4], qboolean brush, vec3_t angles)
{
	float	m[3][3], yaw, pitch, cy, sy, cp, sp, l[3], ll[3];
	float	x = q[0], y = q[1], z = q[2], w = q[3];
	/* columns: images of the local x, y, z axes */
	m[0][0] = 1 - 2*(y*y + z*z); m[0][1] = 2*(x*y + w*z);     m[0][2] = 2*(x*z - w*y);
	m[1][0] = 2*(x*y - w*z);     m[1][1] = 1 - 2*(x*x + z*z); m[1][2] = 2*(y*z + w*x);
	m[2][0] = 2*(x*z + w*y);     m[2][1] = 2*(y*z - w*x);     m[2][2] = 1 - 2*(x*x + y*y);
	yaw = atan2f (m[0][1], m[0][0]);
	pitch = atan2f (m[0][2], sqrtf (m[0][0]*m[0][0] + m[0][1]*m[0][1]));
	/* undo yaw and pitch on the left axis; what remains is roll about x */
	cy = cosf (yaw); sy = sinf (yaw); cp = cosf (pitch); sp = sinf (pitch);
	l[0] = m[1][0]; l[1] = m[1][1]; l[2] = m[1][2];
	ll[0] = cy * l[0] + sy * l[1];		/* Rz(-yaw) */
	ll[1] = -sy * l[0] + cy * l[1];
	ll[2] = l[2];
	{
		/* Ry(pitch) back: the alias renderer applies Ry(-pitch) */
		float x2 = cp * ll[0] + sp * ll[2], z2 = -sp * ll[0] + cp * ll[2];
		(void) x2;
		ll[2] = z2;
	}
	angles[YAW] = yaw * (180.0f / M_PI);
	angles[PITCH] = pitch * (180.0f / M_PI) * (brush ? -1.0f : 1.0f);
	angles[ROLL] = atan2f (ll[2], ll[1]) * (180.0f / M_PI);
}

static void ZPS_AnglesToQuat (const vec3_t angles, qboolean brush, float q[4])
{
	/* q = Rz(yaw) * Ry(-pitch) * Rx(roll) */
	float	yaw = DEG2RAD (angles[YAW]) * 0.5f, pitch = DEG2RAD (angles[PITCH] * (brush ? -1.0f : 1.0f)) * -0.5f, roll = DEG2RAD (angles[ROLL]) * 0.5f;
	float	qz[4] = {0, 0, sinf (yaw), cosf (yaw)}, qy[4] = {0, sinf (pitch), 0, cosf (pitch)}, qx[4] = {sinf (roll), 0, 0, cosf (roll)};
	float	t[4];
#define QMUL(a,b,o) do { float _t[4]; \
	_t[0] = a[3]*b[0] + a[0]*b[3] + a[1]*b[2] - a[2]*b[1]; \
	_t[1] = a[3]*b[1] - a[0]*b[2] + a[1]*b[3] + a[2]*b[0]; \
	_t[2] = a[3]*b[2] + a[0]*b[1] - a[1]*b[0] + a[2]*b[3]; \
	_t[3] = a[3]*b[3] - a[0]*b[0] - a[1]*b[1] - a[2]*b[2]; \
	memcpy (o, _t, sizeof (_t)); } while (0)
	QMUL (qz, qy, t);
	QMUL (t, qx, q);
#undef QMUL
}

static void ZPS_Rotate (const float q[4], const float v[3], float o[3])
{
	float t[3], u[3];
	t[0] = 2 * (q[1]*v[2] - q[2]*v[1]); t[1] = 2 * (q[2]*v[0] - q[0]*v[2]); t[2] = 2 * (q[0]*v[1] - q[1]*v[0]);
	u[0] = q[1]*t[2] - q[2]*t[1]; u[1] = q[2]*t[0] - q[0]*t[2]; u[2] = q[0]*t[1] - q[1]*t[0];
	o[0] = v[0] + q[3]*t[0] + u[0]; o[1] = v[1] + q[3]*t[1] + u[1]; o[2] = v[2] + q[3]*t[2] + u[2];
}

/* ------------------------------------------------------------ props */

static zprop_t *ZPS_Find (zentity_t ent)
{
	int i;
	for (i = 0; i < ZPS_MAXBODIES; i++)
		if (zps_props[i].ent == ent)
			return &zps_props[i];
	return NULL;
}

/* make a live edict a physics prop. shape: ZPHYS_BOX / ZPHYS_SPHERE; size from the
   model bounds when half is NULL. Returns false if the solver is full. */
qboolean Zero_PhysAddProp (edict_t *e, int shape, const float *half, float mass)
{
	zprop_t		*p;
	qmodel_t	*mod;
	float		size[3], q[4], center[3], off[3];
	int		i;
	vec3_t		mins, maxs;

	if (!e || e->free || !ZPS_Ensure ())
		return false;
	if ((p = ZPS_Find (Zero_EntId (e))))
		return true;
	for (i = 0; i < ZPS_MAXBODIES; i++)
		if (!zps_props[i].ent)
			break;
	if (i == ZPS_MAXBODIES)
		return false;
	p = &zps_props[i];
	mod = (e->v.modelindex > 0 && e->v.modelindex < MAX_MODELS) ? sv.models[(int) e->v.modelindex] : NULL;
	p->brush = mod && mod->type == mod_brush;
	if (mod)
	{
		VectorCopy (p->brush ? mod->clipmins : mod->mins, mins);
		VectorCopy (p->brush ? mod->clipmaxs : mod->maxs, maxs);
	}
	else
	{
		VectorCopy (e->v.mins, mins);
		VectorCopy (e->v.maxs, maxs);
	}
	for (i = 0; i < 3; i++)
	{
		off[i] = (mins[i] + maxs[i]) * 0.5f;
		size[i] = half ? half[i] : q_max (1.0f, (maxs[i] - mins[i]) * 0.5f);
	}
	if (shape == ZPHYS_SPHERE && !half)
		size[0] = q_max (size[0], q_max (size[1], size[2]));
	if (half && shape != ZPHYS_BOX)
		size[1] = size[2] = 0;
	ZPS_AnglesToQuat (e->v.angles, p->brush, q);
	ZPS_Rotate (q, off, center);
	VectorAdd (center, e->v.origin, center);
	p->body = zphys_add_body (zps_world, shape, size, mass > 0 ? mass : 20, center, q);
	if (p->body < 0)
		return false;
	VectorCopy (off, p->offset);
	p->ent = Zero_EntId (e);
	/* the server still needs a box for players and missiles to hit */
	e->v.solid = SOLID_BBOX;
	e->v.movetype = MOVETYPE_NONE;
	return true;
}

static void ZPS_Drop (zprop_t *p)
{
	if (zps_world && p->body >= 0)
		zphys_remove_body (zps_world, p->body);
	memset (p, 0, sizeof (*p));
}

void Zero_PhysRemoveProp (edict_t *e)
{
	zprop_t *p = e ? ZPS_Find (Zero_EntId (e)) : NULL;
	if (p)
		ZPS_Drop (p);
}

qboolean Zero_PhysImpulse (edict_t *e, const float *impulse, const float *at)
{
	zprop_t *p = e ? ZPS_Find (Zero_EntId (e)) : NULL;
	float c[3], q[4];
	if (!p)
		return false;
	if (!at)
	{
		zphys_get_body (zps_world, p->body, c, q, NULL);
		at = c;
	}
	zphys_apply_impulse (zps_world, p->body, impulse, at);
	return true;
}

/* radial blast: impulse falls off linearly to zero at radius */
void Zero_PhysBlast (const float *origin, float radius, float force)
{
	int i;
	if (!zps_world || !(radius > 0))
		return;
	for (i = 0; i < ZPS_MAXBODIES; i++)
	{
		float c[3], q[4], d[3], dist, k, imp[3], at[3];
		if (!zps_props[i].ent)
			continue;
		zphys_get_body (zps_world, zps_props[i].body, c, q, NULL);
		VectorSubtract (c, origin, d);
		dist = VectorLength (d);
		if (dist >= radius)
			continue;
		k = force * (1 - dist / radius);
		if (dist < 1) { d[0] = 0; d[1] = 0; d[2] = 1; dist = 1; }
		VectorScale (d, k / dist, imp);
		imp[2] += k * 0.35f;	/* a little lift reads better */
		/* hit slightly off centre (towards the blast) so props also spin */
		VectorMA (c, -4.0f / dist, d, at);
		zphys_apply_impulse (zps_world, zps_props[i].body, imp, at);
	}
}

/* players walking into a prop give it a shove */
static void ZPS_PlayerPush (zprop_t *p, edict_t *e, const float *c)
{
	int i;
	for (i = 1; i <= svs.maxclients; i++)
	{
		edict_t	*pl = EDICT_NUM (i);
		float	d[3], hd, imp[3], speed;
		if (pl->free || !svs.clients[i - 1].active || pl->v.health <= 0)
			continue;
		if (pl->v.absmin[0] > e->v.absmax[0] + 2 || pl->v.absmax[0] < e->v.absmin[0] - 2
			|| pl->v.absmin[1] > e->v.absmax[1] + 2 || pl->v.absmax[1] < e->v.absmin[1] - 2
			|| pl->v.absmin[2] > e->v.absmax[2] || pl->v.absmax[2] < e->v.absmin[2])
			continue;
		VectorSubtract (c, pl->v.origin, d);
		d[2] = 0;
		hd = VectorNormalize (d);
		if (hd < 1)
			continue;
		speed = q_max (120.0f, sqrtf (pl->v.velocity[0]*pl->v.velocity[0] + pl->v.velocity[1]*pl->v.velocity[1]));
		VectorScale (d, speed * 0.25f * ZPS_STEP * 60.0f, imp);	/* gentle, per step */
		{
			float vel[3];
			zphys_get_velocity (zps_world, p->body, vel, NULL);
			if (DotProduct (vel, d) < speed * 0.8f)
			{
				float m_imp[3];
				VectorScale (imp, 20, m_imp);	/* ~mass of a crate */
				zphys_apply_impulse (zps_world, p->body, m_imp, c);
			}
		}
	}
}

/* sv_phys.c, after all entities moved this frame */
void Zero_PhysServerFrame (void)
{
	int	i, steps = 0;
	double	t0;

	if (!zps_world || !z_phys.value)
		return;
	/* props whose entity went away (removed by QC, Lua, a level change) */
	for (i = 0; i < ZPS_MAXBODIES; i++)
		if (zps_props[i].ent)
		{
			edict_t *e = Zero_EntFromId (zps_props[i].ent);
			if (!e || e->free)
				ZPS_Drop (&zps_props[i]);
		}
	zps_accum += host_frametime;
	if (zps_accum > ZPS_STEP * 4)
		zps_accum = ZPS_STEP * 4;	/* a hitch must not snowball */
	t0 = Sys_DoubleTime ();
	while (zps_accum >= ZPS_STEP)
	{
		for (i = 0; i < ZPS_MAXBODIES; i++)
			if (zps_props[i].ent)
			{
				float c[3], q[4];
				edict_t *e = Zero_EntFromId (zps_props[i].ent);
				zphys_get_body (zps_world, zps_props[i].body, c, q, NULL);
				ZPS_PlayerPush (&zps_props[i], e, c);
			}
		zphys_step (zps_world, ZPS_STEP);
		zps_accum -= ZPS_STEP;
		steps++;
	}
	if (steps)
	{
		double ms = (Sys_DoubleTime () - t0) * 1000.0 / steps;
		zps_ms = zps_ms * 0.9 + ms * 0.1;
		if (ms > zps_ms_peak)
			zps_ms_peak = ms;
		zps_steps += steps;
	}
	/* write the bodies back to their entities */
	for (i = 0; i < ZPS_MAXBODIES; i++)
	{
		zprop_t	*p = &zps_props[i];
		edict_t	*e;
		float	c[3], q[4], off[3], half[3];
		int	sleeping, k;
		if (!p->ent)
			continue;
		e = Zero_EntFromId (p->ent);
		zphys_get_body (zps_world, p->body, c, q, &sleeping);
		ZPS_Rotate (q, p->offset, off);
		VectorSubtract (c, off, e->v.origin);
		ZPS_QuatToAngles (q, p->brush, e->v.angles);
		/* collision box for the server: the rotated model bounds, centred on the body */
		for (k = 0; k < 3; k++)
		{
			qmodel_t *mod = sv.models[(int) e->v.modelindex];
			half[k] = mod ? q_max (fabsf (mod->mins[k] - p->offset[k]), fabsf (mod->maxs[k] - p->offset[k])) : 8;
		}
		{
			float r = VectorLength (half) * 0.75f;	/* between the inscribed and the bounding size */
			for (k = 0; k < 3; k++)
			{
				e->v.mins[k] = c[k] - e->v.origin[k] - r;
				e->v.maxs[k] = c[k] - e->v.origin[k] + r;
			}
			e->v.mins[2] = c[2] - e->v.origin[2] - half[2];
			e->v.maxs[2] = c[2] - e->v.origin[2] + half[2];
			VectorSubtract (e->v.maxs, e->v.mins, e->v.size);
		}
		SV_LinkEdict (e, false);
	}
}

/* after a savegame load: engine props come back as plain entities */
void Zero_PhysAfterLoad (void)
{
	int i;
	Zero_PhysReset ();
	for (i = 1; i < sv.num_edicts; i++)
	{
		edict_t *e = EDICT_NUM (i);
		if (!e->free && !strcmp (PR_GetString (e->v.classname), "zphys_prop"))
			Zero_PhysAddProp (e, ZPHYS_BOX, NULL, 30);
	}
}

/* ------------------------------------------------------------ commands */

static void ZPS_Test_f (void)
{
	int		n = Cmd_Argc () > 1 ? atoi (Cmd_Argv (1)) : 6, i, made = 0, idx;
	const char	*model = Cmd_Argc () > 2 ? Cmd_Argv (2) : "maps/b_explob.bsp";
	vec3_t		fwd, right, up, base, pos;
	trace_t		tr;
	edict_t		*e;

	if (!sv.active || !sv_player)
	{
		Con_Printf ("z_phystest: start a map first\n");
		return;
	}
	for (idx = 1; idx < MAX_MODELS && sv.model_precache[idx]; idx++)
		if (!strcmp (sv.model_precache[idx], model))
			break;
	if (idx == MAX_MODELS || !sv.model_precache[idx])
	{
		Con_Printf ("z_phystest: %s is not precached on this map (try maps/b_explob.bsp, maps/b_bh25.bsp, progs/armor.mdl)\n", model);
		return;
	}
	AngleVectors (sv_player->v.v_angle, fwd, right, up);
	fwd[2] = 0;
	VectorNormalize (fwd);
	VectorMA (sv_player->v.origin, 96, fwd, base);
	base[2] += 40;
	for (i = 0; i < n && i < 64; i++)
	{
		VectorMA (base, ((i % 3) - 1) * 40.0f, right, pos);
		pos[2] += (i / 3) * 48.0f;
		tr = SV_Move (sv_player->v.origin, vec3_origin, vec3_origin, pos, MOVE_NOMONSTERS, sv_player);
		if (tr.fraction < 1)
			continue;
		e = ED_Alloc ();
		e->v.classname = PR_SetEngineString ("zphys_prop");
		e->v.model = PR_SetEngineString (sv.model_precache[idx]);
		e->v.modelindex = idx;
		VectorCopy (pos, e->v.origin);
		e->v.angles[YAW] = (float) ((i * 37) % 360);
		if (Zero_PhysAddProp (e, ZPHYS_BOX, NULL, 30))
			made++;
		else
			ED_Free (e);
	}
	Con_Printf ("z_phystest: %d props (%s)\n", made, model);
}

static void ZPS_Boom_f (void)
{
	vec3_t	fwd, right, up, start, end;
	trace_t	tr;
	float	force = Cmd_Argc () > 1 ? atof (Cmd_Argv (1)) : 9000;
	if (!sv.active || !sv_player)
		return;
	AngleVectors (sv_player->v.v_angle, fwd, right, up);
	VectorCopy (sv_player->v.origin, start);
	start[2] += sv_player->v.view_ofs[2];
	VectorMA (start, 2048, fwd, end);
	tr = SV_Move (start, vec3_origin, vec3_origin, end, MOVE_NORMAL, sv_player);
	Zero_PhysBlast (tr.endpos, 256, force);
	/* show it: the regular explosion effect */
	MSG_WriteByte (&sv.datagram, svc_temp_entity);
	MSG_WriteByte (&sv.datagram, TE_EXPLOSION);
	MSG_WriteCoord (&sv.datagram, tr.endpos[0], sv.protocolflags);
	MSG_WriteCoord (&sv.datagram, tr.endpos[1], sv.protocolflags);
	MSG_WriteCoord (&sv.datagram, tr.endpos[2], sv.protocolflags);
}

static void ZPS_Clear_f (void)
{
	int i;
	for (i = 0; i < ZPS_MAXBODIES; i++)
		if (zps_props[i].ent)
		{
			edict_t *e = Zero_EntFromId (zps_props[i].ent);
			ZPS_Drop (&zps_props[i]);
			if (e && !e->free)
				ED_Free (e);
		}
}

static void ZPS_Info_f (void)
{
	int i, n = 0;
	for (i = 0; i < ZPS_MAXBODIES; i++)
		if (zps_props[i].ent)
			n++;
	Con_Printf ("physics: %d props, %d awake, %.3f ms/step (worst %.3f), %d world traces last step, %d steps\n",
		n, zps_world ? zphys_num_awake (zps_world) : 0, zps_ms, zps_ms_peak,
		zps_world ? zphys_num_traces (zps_world) : 0, zps_steps);
	for (i = 0; i < ZPS_MAXBODIES && Cmd_Argc () > 1; i++)
		if (zps_props[i].ent)
		{
			edict_t *e = Zero_EntFromId (zps_props[i].ent);
			if (e)
				Con_Printf ("  %s at %.0f %.0f %.0f angles %.1f %.1f %.1f\n", PR_GetString (e->v.model),
					e->v.origin[0], e->v.origin[1], e->v.origin[2], e->v.angles[0], e->v.angles[1], e->v.angles[2]);
		}
}

void Zero_PhysInit (void)
{
	Cvar_RegisterVariable (&z_phys);
	Cmd_AddCommand ("z_phystest", ZPS_Test_f);
	Cmd_AddCommand ("z_physboom", ZPS_Boom_f);
	Cmd_AddCommand ("z_physclear", ZPS_Clear_f);
	Cmd_AddCommand ("z_physinfo", ZPS_Info_f);
}
