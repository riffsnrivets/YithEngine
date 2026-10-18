/*
Zero Engine -- skeletal models on the server (GPL v2 or later)

The renderer animates skeletal entities on each client; the server never needed
a pose until weapons had to know WHERE they hit. This evaluates the same
zero_skel pose on the server, on demand only (a hit, an attachment query):
sequence = entity frame, time = since the sequence was started (engine.seq or
the server noticing the frame change).

  Zero_SkelSvSeq          start a sequence (records the start time)
  Zero_SkelSvSeqInfo      name / time / duration / done
  Zero_SkelSvAttachment   world position of a named attachment
  Zero_SkelSvHitRay       which hitbox a ray through the entity hits
*/

#include "quakedef.h"
#include "zero.h"
#include "zero_skel.h"

zskel_model_t *Zero_SkelLibModel (qmodel_t *m);

static int	sq_seq[MAX_EDICTS];
static double	sq_start[MAX_EDICTS];
static int	sq_valid[MAX_EDICTS];
/* lag compensation: a past pose for the length of one shot, without touching the clock */
static byte	ov_active[MAX_EDICTS];
static int	ov_frame[MAX_EDICTS];
static double	ov_time[MAX_EDICTS];

void Zero_SkelSvOverride (edict_t *e, int frame, double seq_time)
{
	int n = NUM_FOR_EDICT (e);
	ov_active[n] = 1;
	ov_frame[n] = frame;
	ov_time[n] = seq_time;
}

void Zero_SkelSvOverrideClear (edict_t *e)
{
	ov_active[NUM_FOR_EDICT (e)] = 0;
}

static zskel_pose_t	sv_pose[ZSKEL_MAX_BONES];
static zskel_mat34_t	sv_model[ZSKEL_MAX_BONES];

static zskel_model_t *ZSV_Model (edict_t *e)
{
	int mi = (int) e->v.modelindex;
	if (mi <= 0 || mi >= MAX_MODELS || !sv.models[mi])
		return NULL;
	return Zero_SkelLibModel (sv.models[mi]);
}

/* sequence start bookkeeping; a frame change done elsewhere restarts the clock */
static double ZSV_Time (edict_t *e)
{
	int n = NUM_FOR_EDICT (e);
	if (!sq_valid[n] || sq_seq[n] != (int) e->v.frame)
	{
		sq_valid[n] = 1;
		sq_seq[n] = (int) e->v.frame;
		sq_start[n] = sv.time;
	}
	return sv.time - sq_start[n];
}

void Zero_SkelSvReset (void)
{
	memset (sq_valid, 0, sizeof (sq_valid));
	memset (ov_active, 0, sizeof (ov_active));
}

int Zero_SkelSvFindSeq (edict_t *e, const char *name)
{
	zskel_model_t *m = ZSV_Model (e);
	int i;
	if (!m)
		return -1;
	for (i = 0; i < m->num_sequences; i++)
		if (!q_strcasecmp (m->sequences[i].name, name))
			return i;
	return -1;
}

/* returns false if the entity has no skeletal model or the index is out of range */
qboolean Zero_SkelSvSeq (edict_t *e, int seq)
{
	zskel_model_t *m = ZSV_Model (e);
	int n = NUM_FOR_EDICT (e);
	if (!m || seq < 0 || seq >= m->num_sequences)
		return false;
	if (sq_valid[n] && sq_seq[n] == seq && (int) e->v.frame == seq)
		return true;	/* already playing: keep its clock (clients could not see a restart) */
	e->v.frame = seq;
	sq_valid[n] = 1;
	sq_seq[n] = seq;
	sq_start[n] = sv.time;
	return true;
}

qboolean Zero_SkelSvSeqInfo (edict_t *e, const char **name, int *index, double *time, double *duration, qboolean *done)
{
	zskel_model_t *m = ZSV_Model (e);
	const zskel_sequence_t *s;
	int seq = (int) e->v.frame;
	if (!m || seq < 0 || seq >= m->num_sequences)
		return false;
	s = &m->sequences[seq];
	*name = s->name;
	*index = seq;
	*time = ZSV_Time (e);
	*duration = s->fps > 0 ? s->num_frames / s->fps : 0;
	*done = !s->loop && *time >= *duration;
	return true;
}

/* entity transform, as the renderer builds it: Rz(yaw) Ry(-pitch) Rx(roll) */
static void ZSV_EntityAxes (edict_t *e, float m[12])
{
	float	yaw = DEG2RAD (e->v.angles[YAW]), pitch = DEG2RAD (e->v.angles[PITCH]), roll = DEG2RAD (e->v.angles[ROLL]);
	float	cy = cosf (yaw), sy = sinf (yaw), cp = cosf (pitch), sp = sinf (pitch), cr = cosf (roll), sr = sinf (roll);
	/* columns: forward, left, up */
	float	f[3] = {cy * cp, sy * cp, sp};
	float	l0[3] = {-sy, cy, 0}, u0[3] = {-cy * sp, -sy * sp, cp};
	float	l[3], u[3];
	int	i;
	for (i = 0; i < 3; i++)
	{
		l[i] = l0[i] * cr + u0[i] * sr;
		u[i] = -l0[i] * sr + u0[i] * cr;
	}
	m[0] = f[0]; m[1] = l[0]; m[2] = u[0]; m[3] = e->v.origin[0];
	m[4] = f[1]; m[5] = l[1]; m[6] = u[1]; m[7] = e->v.origin[1];
	m[8] = f[2]; m[9] = l[2]; m[10] = u[2]; m[11] = e->v.origin[2];
}

static void ZSV_Xform (const float m[12], const float in[3], float out[3])
{
	out[0] = m[0]*in[0] + m[1]*in[1] + m[2]*in[2] + m[3];
	out[1] = m[4]*in[0] + m[5]*in[1] + m[6]*in[2] + m[7];
	out[2] = m[8]*in[0] + m[9]*in[1] + m[10]*in[2] + m[11];
}

static void ZSV_XformDir (const float m[12], const float in[3], float out[3])
{
	out[0] = m[0]*in[0] + m[1]*in[1] + m[2]*in[2];
	out[1] = m[4]*in[0] + m[5]*in[1] + m[6]*in[2];
	out[2] = m[8]*in[0] + m[9]*in[1] + m[10]*in[2];
}

static zskel_model_t *ZSV_Pose (edict_t *e)
{
	zskel_model_t *m = ZSV_Model (e);
	int n = NUM_FOR_EDICT (e);
	int seq = ov_active[n] ? ov_frame[n] : (int) e->v.frame;
	double t;
	if (!m || seq < 0 || seq >= m->num_sequences || m->num_bones > ZSKEL_MAX_BONES)
		return NULL;
	t = ov_active[n] ? ov_time[n] : ZSV_Time (e);
	if (zskel_eval_pose (m, seq, t, sv_pose) != ZSKEL_OK)
		return NULL;
	if (zskel_build_matrices (m, sv_pose, sv_model, NULL) != ZSKEL_OK)
		return NULL;
	return m;
}

qboolean Zero_SkelSvAttachment (edict_t *e, const char *name, float out[3])
{
	zskel_model_t	*m = ZSV_Pose (e);
	float		local[3], axes[3][3], E[12];
	int		i;
	if (!m)
		return false;
	for (i = 0; i < m->num_attachments; i++)
		if (!q_strcasecmp (m->attachments[i].name, name))
			break;
	if (i == m->num_attachments || zskel_attachment (m, sv_model, i, local, axes) != ZSKEL_OK)
		return false;
	ZSV_EntityAxes (e, E);
	ZSV_Xform (E, local, out);
	return true;
}

/* ray (start, unit dir) against the hitboxes in the current pose. Returns the group
   (0 = none), the bone name of the box and the entry point. When the ray only
   grazed the entity's bounding box, the box nearest to the ray is taken. */
int Zero_SkelSvHitRay (edict_t *e, const float start[3], const float dir[3], const char **part, float point[3])
{
	zskel_model_t	*m = ZSV_Pose (e);
	float		E[12], best_t = 1e30f, best_miss = 1e30f, nbox_t = 0;
	int		i, best = -1, nbox = -1;

	*part = "";
	if (!m || !m->num_hitboxes)
		return 0;
	ZSV_EntityAxes (e, E);
	for (i = 0; i < m->num_hitboxes; i++)
	{
		zskel_obb_t	obb;
		float		c[3], ax[3][3], ext[3], rs[3], rd[3], t0 = -1e30f, t1 = 1e30f, d[3], miss;
		int		k;
		qboolean	hit = true;
		if (zskel_hitbox (m, sv_model, i, &obb) != ZSKEL_OK)
			continue;
		ZSV_Xform (E, obb.center, c);
		for (k = 0; k < 3; k++)
		{
			ZSV_XformDir (E, obb.half_axis[k], ax[k]);
			ext[k] = VectorLength (ax[k]);
			if (ext[k] > 1e-5f)
				VectorScale (ax[k], 1.0f / ext[k], ax[k]);
		}
		VectorSubtract (start, c, d);
		for (k = 0; k < 3; k++)
		{
			rs[k] = DotProduct (d, ax[k]);
			rd[k] = DotProduct (dir, ax[k]);
			if (fabsf (rd[k]) < 1e-6f)
			{
				if (fabsf (rs[k]) > ext[k]) hit = false;
			}
			else
			{
				float a = (-ext[k] - rs[k]) / rd[k], b = (ext[k] - rs[k]) / rd[k];
				if (a > b) { float tmp = a; a = b; b = tmp; }
				if (a > t0) t0 = a;
				if (b < t1) t1 = b;
			}
		}
		if (hit && t0 <= t1 && t1 >= 0)
		{
			if (t0 < best_t)
			{
				best_t = t0 > 0 ? t0 : 0;
				best = i;
			}
			continue;
		}
		/* distance from the box centre to the ray, for the fallback */
		{
			float t = -DotProduct (d, dir), q[3];
			if (t < 0) t = 0;
			VectorMA (d, t, dir, q);
			miss = VectorLength (q);
			if (miss < best_miss) { best_miss = miss; nbox = i; nbox_t = t; }
		}
	}
	if (best < 0)
	{
		if (nbox < 0)
			return 0;
		best = nbox;
		best_t = nbox_t;	/* the point of the ray closest to that box */
	}
	VectorMA (start, best_t, dir, point);
	*part = m->joints[m->hitboxes[best].bone].name;
	return m->hitboxes[best].group;
}
