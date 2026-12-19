/*
Zero Engine -- skeletal models (GPL v2 or later)

Loads IQM v2 models (Inter-Quake Model, a public domain format by Lee Salzman,
written here from the published layout; no Half-Life SDK code is used) and
draws them with GPU skinning. This is the engine half of ZSKEL (see
team/ZSKEL_SPEC.md); the stand-alone animation library (zero_skel.c) written by
the team is meant to replace the small pose evaluator below once it has been
cross-checked against it.

  - model type mod_skel, file "*.iqm", optional "*.zsk" side file
  - entity .frame selects the sequence (QuakeC compatible); a sequence change
    cross-fades from the old pose over z_skel_fade seconds, GoldSrc style
  - GLSL 1.10 vertex skinning, up to ZSKEL_MAXGPUBONES bones, 4 weights/vertex
  - Turok fog, PS1 mode, render modes and Zero lighting behave as on .mdl
  - z_skel_debug 1 draws bones as lines, attachments as points, hitboxes as wireframes
  - z_skeltest <model> [sequence]: shows a model 96 units in front of you
*/

#include "quakedef.h"
#include "zero.h"
#include "zero_skel.h"	/* animation core by ChatGPT/Codex (task H), engine independent */
#include "zero_phys.h"	/* rigid bodies for ragdolls */
#include <ctype.h>

#define ZSKEL_MAXBONES		256
#define ZSKEL_MAXGPUBONES	64
#define ZSKEL_MAXEVENTS		256
#define ZSKEL_MAXATTACHMENTS	64
#define ZSKEL_MAXHITBOXES	64
#define ZSKEL_MAXCONTROLLERS	4

enum
{
	ZSKEL_AXIS_ROLL  = 0,	/* local +X */
	ZSKEL_AXIS_PITCH = 1,	/* local +Y */
	ZSKEL_AXIS_YAW   = 2	/* local +Z */
};

typedef struct
{
	float	xyz[3];
	float	normal[3];
	float	st[2];
	byte	bone[4];
	byte	weight[4];
} zskelvert_t;

typedef struct
{
	char	name[32];
	int	parent;
	float	t[3], q[4], s[3];	/* bind pose, parent space */
} zskeljoint_t;

typedef struct
{
	char	name[32];
	char	activity[32];
	int	first, num;
	float	fps;
	qboolean loop;
} zskelanim_t;

typedef struct
{
	int	seq;
	int	frame;
	char	name[32];
	char	param[64];
} zskelevent_t;

typedef struct
{
	char	name[32];
	int	bone;
	vec3_t	offset;			/* bone-local offset */
} zskelattach_t;

typedef struct
{
	int	group;
	int	bone;
	vec3_t	mins, maxs;		/* bone-local box */
} zskelhitbox_t;

typedef struct
{
	qboolean active;
	int	bone;
	int	axis;			/* ZSKEL_AXIS_ROLL/PITCH/YAW */
	float	min_deg, max_deg;
} zskelctrl_t;

typedef struct
{
	char		material[64];
	int		firsttri, numtris;
	gltexture_t	*tex;
} zskelmesh_t;

#define ZSKEL_MAXRAG	24
typedef struct
{
	int	bone;
	int	shape;			/* 0 sphere, 1 capsule, 2 box */
	float	radius, length, mass, swing, tmin, tmax;
} zskelrag_t;

typedef struct zskel_s
{
	int		numverts, numtris, numjoints, numanims, numframes, nummeshes;
	zskelvert_t	*verts;
	unsigned int	*indexes;
	zskeljoint_t	*joints;
	float		(*invbind)[12];
	float		*frames;	/* numframes * numjoints * 10 : t xyz, q xyzw, s xyz */
	zskelanim_t	*anims;
	zskelmesh_t	*meshes;
	int		numevents, numattachments, numhitboxes;
	zskelevent_t	*events;
	zskelattach_t	*attachments;
	zskelhitbox_t	*hitboxes;
	zskelctrl_t	controllers[ZSKEL_MAXCONTROLLERS];
	GLuint		vbo, ibo;
	zskel_model_t	*zm;	/* Zero: zero_skel library model (NULL = engine evaluator only) */
	int		numrag;
	zskelrag_t	rag[ZSKEL_MAXRAG];	/* .zsk ragdoll lines */
	qboolean	textures_loaded;
} zskel_t;

extern vec3_t	lightcolor;

cvar_t	z_skel_fade = {"z_skel_fade", "0.1", CVAR_ARCHIVE, 0.0f, NULL, NULL, NULL};
cvar_t	z_skel_gpu = {"z_skel_gpu", "1", CVAR_ARCHIVE, 0.0f, NULL, NULL, NULL};
cvar_t	z_skel_debug = {"z_skel_debug", "0", CVAR_NONE, 0.0f, NULL, NULL, NULL};cvar_t	z_skel_animlod = {"z_skel_animlod", "1", CVAR_ARCHIVE, 0.0f, NULL, NULL, NULL};
cvar_t	z_skel_animlod_dist = {"z_skel_animlod_dist", "600 1400", CVAR_ARCHIVE, 0.0f, NULL, NULL, NULL};
cvar_t	z_skel_share = {"z_skel_share", "1", CVAR_ARCHIVE, 0.0f, NULL, NULL, NULL};
/* cheap path for CPU skinning (no shaders): 1 = one bone per vertex, lighting per bone, and a model whose
   pose did not change is not skinned again. Set by quality tier 0 */
cvar_t	z_skel_cheap = {"z_skel_cheap", "0", CVAR_NONE, 0.0f, NULL, NULL, NULL};
/* animation steps per second; 0 = every frame. A held pose lets the cheap path skip the skinning */
cvar_t	z_skel_animfps = {"z_skel_animfps", "0", CVAR_NONE, 0.0f, NULL, NULL, NULL};

static double ZS_HoldTime (double t)
{
	float	f = z_skel_animfps.value;
	if (f <= 0)
		return t;
	return floor (t * f + 1e-6) / f;
}

/* ---------------------------------------------------------------- math */

static void ZS_TransformPoint (const float m[12], const vec3_t in, vec3_t out)
{
	float x = in[0], y = in[1], z = in[2];
	out[0] = m[0]*x + m[1]*y + m[2]*z  + m[3];
	out[1] = m[4]*x + m[5]*y + m[6]*z  + m[7];
	out[2] = m[8]*x + m[9]*y + m[10]*z + m[11];
}

static void ZS_QuatMul (const float a[4], const float b[4], float out[4])
{
	float q[4];
	q[0] = a[3]*b[0] + a[0]*b[3] + a[1]*b[2] - a[2]*b[1];
	q[1] = a[3]*b[1] - a[0]*b[2] + a[1]*b[3] + a[2]*b[0];
	q[2] = a[3]*b[2] + a[0]*b[1] - a[1]*b[0] + a[2]*b[3];
	q[3] = a[3]*b[3] - a[0]*b[0] - a[1]*b[1] - a[2]*b[2];
	memcpy (out, q, sizeof (q));
}

static void ZS_Matrix (const float t[3], const float q[4], const float s[3], float m[12])
{
	float x = q[0], y = q[1], z = q[2], w = q[3];
	float xx = x*x, yy = y*y, zz = z*z, xy = x*y, xz = x*z, yz = y*z, wx = w*x, wy = w*y, wz = w*z;
	m[0] = (1 - 2*(yy + zz)) * s[0];	m[1] = 2*(xy - wz) * s[1];		m[2] = 2*(xz + wy) * s[2];		m[3] = t[0];
	m[4] = 2*(xy + wz) * s[0];		m[5] = (1 - 2*(xx + zz)) * s[1];	m[6] = 2*(yz - wx) * s[2];		m[7] = t[1];
	m[8] = 2*(xz - wy) * s[0];		m[9] = 2*(yz + wx) * s[1];		m[10] = (1 - 2*(xx + yy)) * s[2];	m[11] = t[2];
}

static void ZS_Mul (const float a[12], const float b[12], float o[12])
{
	int r;
	for (r = 0; r < 3; r++)
	{
		const float *ar = a + r*4;
		o[r*4+0] = ar[0]*b[0] + ar[1]*b[4] + ar[2]*b[8];
		o[r*4+1] = ar[0]*b[1] + ar[1]*b[5] + ar[2]*b[9];
		o[r*4+2] = ar[0]*b[2] + ar[1]*b[6] + ar[2]*b[10];
		o[r*4+3] = ar[0]*b[3] + ar[1]*b[7] + ar[2]*b[11] + ar[3];
	}
}

static qboolean ZS_Invert (const float m[12], float o[12])
{
	float a = m[0], b = m[1], c = m[2], d = m[4], e = m[5], f = m[6], g = m[8], h = m[9], i = m[10];
	float A = e*i - f*h, B = -(d*i - f*g), C = d*h - e*g;
	float det = a*A + b*B + c*C, id;
	if (fabs (det) < 1e-12f)
		return false;
	id = 1.0f / det;
	o[0] = A*id;		o[1] = -(b*i - c*h)*id;	o[2] = (b*f - c*e)*id;
	o[4] = B*id;		o[5] = (a*i - c*g)*id;		o[6] = -(a*f - c*d)*id;
	o[8] = C*id;		o[9] = -(a*h - b*g)*id;	o[10] = (a*e - b*d)*id;
	o[3] = -(o[0]*m[3] + o[1]*m[7] + o[2]*m[11]);
	o[7] = -(o[4]*m[3] + o[5]*m[7] + o[6]*m[11]);
	o[11] = -(o[8]*m[3] + o[9]*m[7] + o[10]*m[11]);
	return true;
}

/* blends two TRS sets (10 floats each), quaternions by normalised lerp on the short arc */
static void ZS_LerpTRS (const float *a, const float *b, float t, float *o)
{
	int	i;
	float	d, sign, len;
	for (i = 0; i < 3; i++)
	{
		o[i] = a[i] + (b[i] - a[i]) * t;
		o[7+i] = a[7+i] + (b[7+i] - a[7+i]) * t;
	}
	d = a[3]*b[3] + a[4]*b[4] + a[5]*b[5] + a[6]*b[6];
	sign = d < 0 ? -1.0f : 1.0f;
	for (i = 3; i < 7; i++)
		o[i] = a[i] + (b[i]*sign - a[i]) * t;
	len = sqrt (o[3]*o[3] + o[4]*o[4] + o[5]*o[5] + o[6]*o[6]);
	if (len > 0)
		for (i = 3; i < 7; i++)
			o[i] /= len;
}

/* local TRS of every joint for animation `anim` at `time` seconds */
static void ZS_EvalAnim (const zskel_t *sk, int anim, double time, float *out)
{
	const zskelanim_t	*a;
	double	f;
	int	f0, f1, j;
	float	frac;

	if (anim < 0 || anim >= sk->numanims || sk->numframes <= 0)
	{
		for (j = 0; j < sk->numjoints; j++)
		{
			memcpy (out + j*10, sk->joints[j].t, 3*sizeof(float));
			memcpy (out + j*10 + 3, sk->joints[j].q, 4*sizeof(float));
			memcpy (out + j*10 + 7, sk->joints[j].s, 3*sizeof(float));
		}
		return;
	}
	a = &sk->anims[anim];
	f = time * (a->fps > 0 ? a->fps : 10);
	if (a->loop)
	{
		f = fmod (f, (double) a->num);
		if (f < 0)
			f += a->num;
		f0 = (int) f;
		f1 = (f0 + 1) % a->num;
	}
	else
	{
		if (f > a->num - 1)
			f = a->num - 1;
		if (f < 0)
			f = 0;
		f0 = (int) f;
		f1 = q_min (f0 + 1, a->num - 1);
	}
	frac = (float)(f - f0);
	for (j = 0; j < sk->numjoints; j++)
		ZS_LerpTRS (sk->frames + ((a->first + f0) * sk->numjoints + j) * 10,
			    sk->frames + ((a->first + f1) * sk->numjoints + j) * 10, frac, out + j*10);
}

/* ---------------------------------------------------------------- loading */

#define IQM_POSITION	0
#define IQM_TEXCOORD	1
#define IQM_NORMAL	2
#define IQM_BLENDINDEXES 4
#define IQM_BLENDWEIGHTS 5
#define IQM_UBYTE	1
#define IQM_FLOAT	7

static const char *ZS_Text (const byte *buf, unsigned len, unsigned ofs_text, unsigned num_text, unsigned ofs)
{
	if (ofs >= num_text || ofs_text + num_text > len)
		return "";
	return (const char *) buf + ofs_text + ofs;
}

#define ZS_IN(ofs, size)	((unsigned long long)(ofs) + (unsigned long long)(size) <= (unsigned long long)(len))

static void ZS_LoadZSK (qmodel_t *mod, zskel_t *sk, const char *loadname);

void Mod_LoadSkelModel (qmodel_t *mod, const byte *buf, int len)
{
	const unsigned	*h = (const unsigned *)(buf + 16);
	unsigned	version, num_text, ofs_text, num_meshes, ofs_meshes, num_va, num_verts, ofs_va;
	unsigned	num_tris, ofs_tris, num_joints, ofs_joints, num_poses, ofs_poses, num_anims, ofs_anims;
	unsigned	num_frames, num_framechannels, ofs_frames;
	zskel_t		*sk;
	const float	*pos = NULL, *nrm = NULL, *st = NULL;
	const byte	*bidx = NULL, *bw = NULL;
	unsigned	i, j, k;
	float		(*bindmodel)[12];
	vec3_t		mins, maxs;
	float		radius;
	char		loadname[32];

	COM_FileBase (mod->name, loadname, sizeof (loadname));
	if (len < 124)
		Host_Error ("%s: truncated IQM", mod->name);
	version = LittleLong (h[0]);
	if (version != 2)
		Host_Error ("%s: IQM version %u, expected 2", mod->name, version);
	num_text = LittleLong (h[3]);	ofs_text = LittleLong (h[4]);
	num_meshes = LittleLong (h[5]);	ofs_meshes = LittleLong (h[6]);
	num_va = LittleLong (h[7]);	num_verts = LittleLong (h[8]);	ofs_va = LittleLong (h[9]);
	num_tris = LittleLong (h[10]);	ofs_tris = LittleLong (h[11]);
	num_joints = LittleLong (h[13]);	ofs_joints = LittleLong (h[14]);
	num_poses = LittleLong (h[15]);	ofs_poses = LittleLong (h[16]);
	num_anims = LittleLong (h[17]);	ofs_anims = LittleLong (h[18]);
	num_frames = LittleLong (h[19]);	num_framechannels = LittleLong (h[20]);	ofs_frames = LittleLong (h[21]);

	if (!ZS_IN (ofs_text, num_text) || !ZS_IN (ofs_meshes, num_meshes * 24) || !ZS_IN (ofs_va, num_va * 20)
	 || !ZS_IN (ofs_tris, num_tris * 12) || !ZS_IN (ofs_joints, num_joints * 48) || !ZS_IN (ofs_poses, num_poses * 88)
	 || !ZS_IN (ofs_anims, num_anims * 20) || !ZS_IN (ofs_frames, (unsigned long long) num_frames * num_framechannels * 2))
		Host_Error ("%s: IQM offsets out of range", mod->name);
	if (num_joints > ZSKEL_MAXBONES || (num_poses && num_poses != num_joints))
		Host_Error ("%s: %u joints / %u poses (max %d, must match)", mod->name, num_joints, num_poses, ZSKEL_MAXBONES);
	if (!num_verts || !num_tris)
		Host_Error ("%s: IQM without geometry", mod->name);

	for (i = 0; i < num_va; i++)
	{
		const unsigned *va = (const unsigned *)(buf + ofs_va + i * 20);
		unsigned type = LittleLong (va[0]), format = LittleLong (va[2]), size = LittleLong (va[3]), ofs = LittleLong (va[4]);
		unsigned esize = (format == IQM_FLOAT) ? 4 : 1;
		if (!ZS_IN (ofs, (unsigned long long) num_verts * size * esize))
			Host_Error ("%s: vertex array out of range", mod->name);
		if (type == IQM_POSITION && format == IQM_FLOAT && size == 3) pos = (const float *)(buf + ofs);
		else if (type == IQM_NORMAL && format == IQM_FLOAT && size == 3) nrm = (const float *)(buf + ofs);
		else if (type == IQM_TEXCOORD && format == IQM_FLOAT && size == 2) st = (const float *)(buf + ofs);
		else if (type == IQM_BLENDINDEXES && format == IQM_UBYTE && size == 4) bidx = buf + ofs;
		else if (type == IQM_BLENDWEIGHTS && format == IQM_UBYTE && size == 4) bw = buf + ofs;
	}
	if (!pos)
		Host_Error ("%s: IQM has no float3 positions", mod->name);

	sk = (zskel_t *) Hunk_AllocName (sizeof (zskel_t), loadname);
	sk->numverts = num_verts;
	sk->numtris = num_tris;
	sk->numjoints = num_joints;
	sk->numanims = num_anims;
	sk->numframes = num_frames;
	sk->nummeshes = num_meshes;

	/* vertices */
	sk->verts = (zskelvert_t *) Hunk_AllocName (num_verts * sizeof (zskelvert_t), loadname);
	mins[0] = mins[1] = mins[2] = 99999;
	maxs[0] = maxs[1] = maxs[2] = -99999;
	for (i = 0; i < num_verts; i++)
	{
		zskelvert_t *v = &sk->verts[i];
		int sum = 0;
		for (k = 0; k < 3; k++)
			v->xyz[k] = LittleFloat (pos[i*3+k]);
		for (k = 0; k < 3; k++)
		{
			mins[k] = q_min (mins[k], v->xyz[k]);
			maxs[k] = q_max (maxs[k], v->xyz[k]);
		}
		if (nrm)
			for (k = 0; k < 3; k++)
				v->normal[k] = LittleFloat (nrm[i*3+k]);
		else
			v->normal[2] = 1;
		if (st)
		{
			v->st[0] = LittleFloat (st[i*2]);
			v->st[1] = LittleFloat (st[i*2+1]);
		}
		for (k = 0; k < 4; k++)
		{
			v->bone[k] = bidx ? bidx[i*4+k] : 0;
			v->weight[k] = bw ? bw[i*4+k] : (k == 0 ? 255 : 0);
			if (v->bone[k] >= num_joints && num_joints)
				v->bone[k] = 0, v->weight[k] = 0;
			sum += v->weight[k];
		}
		if (!sum)
		{
			v->bone[0] = 0;
			v->weight[0] = 255;
		}
		else if (sum != 255)	/* renormalise so the shader can rely on weights summing to one */
		{
			int acc = 0;
			for (k = 0; k < 3; k++)
				acc += (v->weight[k] = (byte)((v->weight[k] * 255 + sum / 2) / sum));
			v->weight[3] = (byte) q_max (0, 255 - acc);
		}
	}

	/* triangles: Quake's GL setup culls with clockwise front faces. IQM is meant to be
	   counter-clockwise, but our Blender exporter (zero_export_skel.py) writes clockwise, so the
	   winding is read from the file: compare each triangle's geometric normal with its vertex
	   normals and flip only counter-clockwise models. Without normals, assume the IQM convention. */
	{
		int	ccw = 0, cw = 0;
		qboolean flip = true;
		for (i = 0; i < num_tris && nrm; i++)
		{
			const unsigned *t = (const unsigned *)(buf + ofs_tris + i * 12);
			unsigned a = LittleLong (t[0]), b = LittleLong (t[1]), c = LittleLong (t[2]);
			vec3_t e1, e2, g, n;
			if (a >= num_verts || b >= num_verts || c >= num_verts)
				continue;	/* reported below */
			VectorSubtract (sk->verts[b].xyz, sk->verts[a].xyz, e1);
			VectorSubtract (sk->verts[c].xyz, sk->verts[a].xyz, e2);
			CrossProduct (e1, e2, g);
			VectorAdd (sk->verts[a].normal, sk->verts[b].normal, n);
			VectorAdd (n, sk->verts[c].normal, n);
			if (DotProduct (g, n) > 0)
				ccw++;
			else if (DotProduct (g, n) < 0)
				cw++;
		}
		if (cw > ccw)
			flip = false;
		Con_DPrintf ("%s: %d counter-clockwise, %d clockwise triangles -> %s\n", mod->name, ccw, cw,
			flip ? "flipped" : "kept");
		sk->indexes = (unsigned int *) Hunk_AllocName (num_tris * 3 * sizeof (unsigned int), loadname);
		for (i = 0; i < num_tris; i++)
		{
			const unsigned *t = (const unsigned *)(buf + ofs_tris + i * 12);
			unsigned a = LittleLong (t[0]), b = LittleLong (t[1]), c = LittleLong (t[2]);
			if (a >= num_verts || b >= num_verts || c >= num_verts)
				Host_Error ("%s: triangle %u references a missing vertex", mod->name, i);
			sk->indexes[i*3] = a;
			sk->indexes[i*3+1] = flip ? c : b;
			sk->indexes[i*3+2] = flip ? b : c;
		}
	}

	/* meshes and their skins: models/<material>.(tga|png|pcx), next to the model first */
	sk->meshes = (zskelmesh_t *) Hunk_AllocName (q_max (1u, num_meshes) * sizeof (zskelmesh_t), loadname);
	if (!num_meshes)
	{
		sk->nummeshes = 1;
		sk->meshes[0].numtris = num_tris;
	}
	for (i = 0; i < num_meshes; i++)
	{
		const unsigned *m = (const unsigned *)(buf + ofs_meshes + i * 24);
		zskelmesh_t *zm = &sk->meshes[i];
		q_strlcpy (zm->material, ZS_Text (buf, len, ofs_text, num_text, LittleLong (m[1])), sizeof (zm->material));
		zm->firsttri = LittleLong (m[4]);
		zm->numtris = LittleLong (m[5]);
		if (zm->firsttri + zm->numtris > (int) num_tris)
			Host_Error ("%s: mesh %u out of range", mod->name, i);
	}

	/* joints, bind pose and its inverse */
	sk->joints = (zskeljoint_t *) Hunk_AllocName (q_max (1u, num_joints) * sizeof (zskeljoint_t), loadname);
	sk->invbind = (float (*)[12]) Hunk_AllocName (q_max (1u, num_joints) * sizeof (float[12]), loadname);
	bindmodel = (float (*)[12]) malloc (q_max (1u, num_joints) * sizeof (float[12]));
	for (i = 0; i < num_joints; i++)
	{
		const byte *jb = buf + ofs_joints + i * 48;
		zskeljoint_t *zj = &sk->joints[i];
		float local[12];
		q_strlcpy (zj->name, ZS_Text (buf, len, ofs_text, num_text, LittleLong (*(const unsigned *) jb)), sizeof (zj->name));
		zj->parent = LittleLong (*(const int *)(jb + 4));
		if (zj->parent >= (int) i)
			Host_Error ("%s: joint %u has parent %d (parents must come first)", mod->name, i, zj->parent);
		for (k = 0; k < 3; k++) zj->t[k] = LittleFloat (((const float *)(jb + 8))[k]);
		for (k = 0; k < 4; k++) zj->q[k] = LittleFloat (((const float *)(jb + 20))[k]);
		for (k = 0; k < 3; k++) zj->s[k] = LittleFloat (((const float *)(jb + 36))[k]);
		ZS_Matrix (zj->t, zj->q, zj->s, local);
		if (zj->parent >= 0)
			ZS_Mul (bindmodel[zj->parent], local, bindmodel[i]);
		else
			memcpy (bindmodel[i], local, sizeof (local));
		if (!ZS_Invert (bindmodel[i], sk->invbind[i]))
			Host_Error ("%s: joint %s has a degenerate bind pose", mod->name, zj->name);
	}
	free (bindmodel);

	/* animations: decode every frame to float TRS once, so drawing never touches the packed data */
	sk->anims = (zskelanim_t *) Hunk_AllocName (q_max (1u, num_anims) * sizeof (zskelanim_t), loadname);
	for (i = 0; i < num_anims; i++)
	{
		const unsigned *a = (const unsigned *)(buf + ofs_anims + i * 20);
		zskelanim_t *za = &sk->anims[i];
		q_strlcpy (za->name, ZS_Text (buf, len, ofs_text, num_text, LittleLong (a[0])), sizeof (za->name));
		za->first = LittleLong (a[1]);
		za->num = LittleLong (a[2]);
		za->fps = LittleFloat (*(const float *)&a[3]);
		za->loop = (LittleLong (a[4]) & 1) != 0;
		if (za->num <= 0 || za->first + za->num > (int) num_frames)
			Host_Error ("%s: animation %s out of range", mod->name, za->name);
	}
	if (num_frames && num_joints)
	{
		const unsigned short *fd = (const unsigned short *)(buf + ofs_frames);
		unsigned used = 0;
		sk->frames = (float *) Hunk_AllocName (num_frames * num_joints * 10 * sizeof (float), loadname);
		for (i = 0; i < num_frames; i++)
			for (j = 0; j < num_joints; j++)
			{
				const byte *pb = buf + ofs_poses + j * 88;
				unsigned mask = LittleLong (*(const unsigned *)(pb + 4));
				const float *chofs = (const float *)(pb + 8), *chscale = (const float *)(pb + 48);
				float *o = sk->frames + (i * num_joints + j) * 10;
				for (k = 0; k < 10; k++)
				{
					o[k] = LittleFloat (chofs[k]);
					if (mask & (1u << k))
					{
						if (used >= num_frames * num_framechannels)
							Host_Error ("%s: frame data too short", mod->name);
						o[k] += (unsigned short) LittleShort (fd[used++]) * LittleFloat (chscale[k]);
					}
				}
			}
	}

	/* bounds: bind pose padded, animation may reach further (good enough for culling) */
	radius = 0;
	for (k = 0; k < 3; k++)
	{
		float pad = (maxs[k] - mins[k]) * 0.25f + 8;
		mins[k] -= pad;
		maxs[k] += pad;
		radius = q_max (radius, q_max (fabs (mins[k]), fabs (maxs[k])));
	}
	VectorCopy (mins, mod->mins);
	VectorCopy (maxs, mod->maxs);
	for (k = 0; k < 3; k++)
	{
		mod->ymins[k] = mod->rmins[k] = -radius;
		mod->ymaxs[k] = mod->rmaxs[k] = radius;
	}
	mod->ymins[2] = mod->mins[2];
	mod->ymaxs[2] = mod->maxs[2];

	mod->type = mod_skel;
	mod->numframes = q_max (1, sk->numanims);
	mod->synctype = ST_SYNC;
	mod->flags = 0;
	mod->skel = sk;

	ZS_LoadZSK (mod, sk, loadname);

	/* the same file through the tested zero_skel library: it becomes the pose source */
	sk->zm = (zskel_model_t *) calloc (1, sizeof (zskel_model_t));
	if (sk->zm && zskel_load_iqm (buf, len, sk->zm, NULL) == ZSKEL_OK && sk->zm->num_bones == sk->numjoints
	    && sk->zm->num_sequences == sk->numanims)
	{
		char	zskpath[MAX_QPATH], *text;
		int	r;
		COM_StripExtension (mod->name, zskpath, sizeof (zskpath));
		q_strlcat (zskpath, ".zsk", sizeof (zskpath));
		text = (char *) COM_LoadMallocFile (zskpath, NULL);
		if (text)
		{
			if ((r = zskel_parse_zsk (text, sk->zm)) != ZSKEL_OK)
				Con_Printf ("%s: zero_skel could not parse the .zsk (%d), using defaults\n", mod->name, r);
			free (text);
		}
	}
	else
	{
		Con_Printf ("%s: zero_skel library rejected the model, engine evaluator used\n", mod->name);
		if (sk->zm)
		{
			if (sk->zm->storage)
				zskel_release (sk->zm, NULL);
			free (sk->zm);
		}
		sk->zm = NULL;
	}
}

static void ZS_VCacheClear (void);
void Mod_SkelFree (qmodel_t *mod)
{
	ZS_VCacheClear ();
	zskel_t *sk = (zskel_t *) mod->skel;
	Zero_SkelClearCache ();
	if (!sk || !sk->zm)
		return;
	zskel_release (sk->zm, NULL);
	free (sk->zm);
	sk->zm = NULL;
}

/* ---------------------------------------------------------------- .zsk sidecar */

static int ZS_FindBone (const zskel_t *sk, const char *name)
{
	int i;
	for (i = 0; i < sk->numjoints; i++)
		if (!strcmp (sk->joints[i].name, name))
			return i;
	return -1;
}

static int ZS_FindAnim (const zskel_t *sk, const char *name)
{
	int i;
	for (i = 0; i < sk->numanims; i++)
		if (!strcmp (sk->anims[i].name, name))
			return i;
	return -1;
}

/* Tokenizes a single .zsk line in-place; supports // comments and quoted tokens. */
static int ZS_TokenizeLine (char *line, char *tok[32])
{
	char	*r = line, *w = line;
	int	n = 0;

	while (*r)
	{
		qboolean quoted = false;
		while (*r && isspace ((unsigned char)*r))
			r++;
		if (!*r || (r[0] == '/' && r[1] == '/'))
			break;
		if (n >= 32)
			return -1;
		tok[n++] = w;
		if (*r == '"')
		{
			quoted = true;
			r++;
		}
		while (*r)
		{
			if (quoted)
			{
				if (*r == '"')
					break;
				if (*r == '\\' && (r[1] == '"' || r[1] == '\\'))
					r++;
			}
			else if (isspace ((unsigned char)*r) || (r[0] == '/' && r[1] == '/'))
				break;
			*w++ = *r++;
		}
		if (quoted)
		{
			if (*r != '"')
				return -1;
			r++;
		}
		if (r[0] == '/' && r[1] == '/')
		{
			*w = 0;
			break;
		}
		if (*r)
			r++;
		*w++ = 0;
	}
	return n;
}

static void ZS_LoadZSK (qmodel_t *mod, zskel_t *sk, const char *loadname)
{
	char		zskpath[MAX_QPATH];
	char		*text, *cur, *nl;
	zskelevent_t	ev_tmp[ZSKEL_MAXEVENTS];
	zskelattach_t	att_tmp[ZSKEL_MAXATTACHMENTS];
	zskelhitbox_t	hb_tmp[ZSKEL_MAXHITBOXES];
	int		num_ev = 0, num_att = 0, num_hb = 0;
	int		lineno = 0;

	COM_StripExtension (mod->name, zskpath, sizeof (zskpath));
	q_strlcat (zskpath, ".zsk", sizeof (zskpath));

	text = (char *) COM_LoadMallocFile (zskpath, NULL);
	if (!text)
		return;

	cur = text;
	while (*cur)
	{
		char	*tok[32];
		int	n, i;

		lineno++;
		nl = strchr (cur, '\n');
		if (nl)
		{
			if (nl > cur && nl[-1] == '\r')
				nl[-1] = 0;
			*nl = 0;
		}

		n = ZS_TokenizeLine (cur, tok);
		if (n > 0)
		{
			if (!strcmp (tok[0], "sequence"))
			{
				int seq = (n >= 4 && !strcmp (tok[2], "fps")) ? ZS_FindAnim (sk, tok[1]) : -1;
				if (seq >= 0)
				{
					zskelanim_t *za = &sk->anims[seq];
					float fps = (float) atof (tok[3]);
					if (fps > 0.0f)
						za->fps = fps;
					za->loop = false;
					za->activity[0] = 0;
					for (i = 4; i < n; i++)
					{
						if (!strcmp (tok[i], "loop"))
							za->loop = true;
						else if (!strcmp (tok[i], "activity") && i + 1 < n)
							q_strlcpy (za->activity, tok[++i], sizeof (za->activity));
					}
				}
				else
					Con_DPrintf ("%s:%d: bad sequence '%s'\n", zskpath, lineno, n >= 2 ? tok[1] : "");
			}
			else if (!strcmp (tok[0], "event"))
			{
				int seq = (n >= 4) ? ZS_FindAnim (sk, tok[1]) : -1;
				int frame = (n >= 4) ? atoi (tok[2]) : -1;
				if (seq >= 0 && frame >= 0 && frame < sk->anims[seq].num && num_ev < ZSKEL_MAXEVENTS)
				{
					zskelevent_t *ev = &ev_tmp[num_ev++];
					memset (ev, 0, sizeof (*ev));
					ev->seq = seq;
					ev->frame = frame;
					q_strlcpy (ev->name, tok[3], sizeof (ev->name));
					for (i = 4; i < n; i++)
					{
						if (i > 4)
							q_strlcat (ev->param, " ", sizeof (ev->param));
						q_strlcat (ev->param, tok[i], sizeof (ev->param));
					}
				}
				else
					Con_DPrintf ("%s:%d: ignored event\n", zskpath, lineno);
			}
			else if (!strcmp (tok[0], "attachment"))
			{
				int bone = (n == 6) ? ZS_FindBone (sk, tok[2]) : -1;
				if (bone >= 0 && num_att < ZSKEL_MAXATTACHMENTS)
				{
					zskelattach_t *a = &att_tmp[num_att++];
					q_strlcpy (a->name, tok[1], sizeof (a->name));
					a->bone = bone;
					a->offset[0] = (float) atof (tok[3]);
					a->offset[1] = (float) atof (tok[4]);
					a->offset[2] = (float) atof (tok[5]);
				}
				else
					Con_DPrintf ("%s:%d: ignored attachment\n", zskpath, lineno);
			}
			else if (!strcmp (tok[0], "hitbox"))
			{
				int bone = (n == 9) ? ZS_FindBone (sk, tok[2]) : -1;
				if (bone >= 0 && num_hb < ZSKEL_MAXHITBOXES)
				{
					zskelhitbox_t *hb = &hb_tmp[num_hb++];
					int k;
					hb->group = atoi (tok[1]);
					hb->bone = bone;
					for (k = 0; k < 3; k++)
					{
						float mn = (float) atof (tok[3 + k]);
						float mx = (float) atof (tok[6 + k]);
						hb->mins[k] = q_min (mn, mx);
						hb->maxs[k] = q_max (mn, mx);
					}
				}
				else
					Con_DPrintf ("%s:%d: ignored hitbox\n", zskpath, lineno);
			}
			else if (!strcmp (tok[0], "ragdoll"))
			{
				/* ragdoll <bone> <capsule|sphere|box> <radius> <length> <mass> <swing> <twist_min> <twist_max> */
				int bone = (n == 9) ? ZS_FindBone (sk, tok[1]) : -1;
				if (bone >= 0 && sk->numrag < ZSKEL_MAXRAG)
				{
					zskelrag_t *r = &sk->rag[sk->numrag++];
					r->bone = bone;
					r->shape = !strcmp (tok[2], "sphere") ? 0 : !strcmp (tok[2], "box") ? 2 : 1;
					r->radius = q_max (0.25f, (float) atof (tok[3]));
					r->length = q_max (0.0f, (float) atof (tok[4]));
					r->mass = q_max (0.05f, (float) atof (tok[5]));
					r->swing = (float) atof (tok[6]);
					r->tmin = (float) atof (tok[7]);
					r->tmax = (float) atof (tok[8]);
				}
				else
					Con_DPrintf ("%s:%d: ignored ragdoll line\n", zskpath, lineno);
			}
			else if (!strcmp (tok[0], "controller"))
			{
				int idx = (n == 6) ? atoi (tok[1]) : -1;
				int bone = (n == 6) ? ZS_FindBone (sk, tok[2]) : -1;
				if (idx >= 0 && idx < ZSKEL_MAXCONTROLLERS && bone >= 0)
				{
					zskelctrl_t *c = &sk->controllers[idx];
					float mn = (float) atof (tok[4]);
					float mx = (float) atof (tok[5]);
					c->active = true;
					c->bone = bone;
					if (!strcmp (tok[3], "pitch"))
						c->axis = ZSKEL_AXIS_PITCH;
					else if (!strcmp (tok[3], "yaw"))
						c->axis = ZSKEL_AXIS_YAW;
					else
						c->axis = ZSKEL_AXIS_ROLL;
					c->min_deg = q_min (mn, mx);
					c->max_deg = q_max (mn, mx);
				}
				else
					Con_DPrintf ("%s:%d: ignored controller\n", zskpath, lineno);
			}
		}

		if (!nl)
			break;
		cur = nl + 1;
	}

	if (num_ev > 0)
	{
		sk->numevents = num_ev;
		sk->events = (zskelevent_t *) Hunk_AllocName (num_ev * sizeof (zskelevent_t), loadname);
		memcpy (sk->events, ev_tmp, num_ev * sizeof (zskelevent_t));
	}
	if (num_att > 0)
	{
		sk->numattachments = num_att;
		sk->attachments = (zskelattach_t *) Hunk_AllocName (num_att * sizeof (zskelattach_t), loadname);
		memcpy (sk->attachments, att_tmp, num_att * sizeof (zskelattach_t));
	}
	if (num_hb > 0)
	{
		sk->numhitboxes = num_hb;
		sk->hitboxes = (zskelhitbox_t *) Hunk_AllocName (num_hb * sizeof (zskelhitbox_t), loadname);
		memcpy (sk->hitboxes, hb_tmp, num_hb * sizeof (zskelhitbox_t));
	}

	free (text);
}

/* textures are loaded on first draw (a dedicated server never needs them) */
static void ZS_LoadTextures (qmodel_t *mod, zskel_t *sk)
{
	int	i, w, h, mark;
	byte	*data;
	char	base[MAX_QPATH], dir[MAX_QPATH], path[MAX_QPATH];

	q_strlcpy (dir, mod->name, sizeof (dir));
	COM_StripExtension (dir, base, sizeof (base));
	{
		char *slash = strrchr (base, '/');
		if (slash) slash[1] = 0; else base[0] = 0;
	}
	for (i = 0; i < sk->nummeshes; i++)
	{
		zskelmesh_t *m = &sk->meshes[i];
		mark = Hunk_LowMark ();
		data = NULL;
		if (m->material[0])
		{
			COM_StripExtension (m->material, dir, sizeof (dir));
			q_snprintf (path, sizeof (path), "%s%s", base, dir);
			data = Image_LoadImage (path, &w, &h);
			if (!data)
			{
				q_snprintf (path, sizeof (path), "%s", dir);
				data = Image_LoadImage (path, &w, &h);
			}
		}
		if (data)
			m->tex = TexMgr_LoadImage (mod, path, w, h, SRC_RGBA, data, path, 0, TEXPREF_MIPMAP | TEXPREF_ALPHA);
		else
		{
			Con_DPrintf ("%s: no skin for material \"%s\"\n", mod->name, m->material);
			m->tex = notexture;
		}
		Hunk_FreeToLowMark (mark);
	}
}

void Mod_SkelFreeGL (qmodel_t *mod)
{
	zskel_t *sk = (zskel_t *) mod->skel;
	Zero_SkelClearCache ();
	if (!sk)
		return;
	if (sk->vbo) GL_DeleteBuffersFunc (1, &sk->vbo);
	if (sk->ibo) GL_DeleteBuffersFunc (1, &sk->ibo);
	sk->vbo = sk->ibo = 0;
}

/* ---------------------------------------------------------------- drawing */

static GLuint	zs_program;
static GLint	zs_bonesLoc, zs_shadevecLoc, zs_lightLoc, zs_texLoc, zs_overbrightLoc, zs_ps1Loc;
static int	zs_maxgpubones;
typedef void (APIENTRY *zUniform4fv_t) (GLint loc, GLsizei count, const GLfloat *v);
static zUniform4fv_t qglUniform4fv;
static float	zs_bonebuf[ZSKEL_MAXBONES][12];
static float	zs_modelbuf[ZSKEL_MAXBONES][12];

void GLSkel_CreateShaders (void)
{
	static const glsl_attrib_binding_t bindings[] = {
		{ "Pos", 0 }, { "Nrm", 1 }, { "Tc", 2 }, { "BIdx", 3 }, { "BW", 4 }
	};
	char		vert[4096];
	GLint		comps = 0;
	const char	*frag =
		"#version 110\n"
		"uniform sampler2D Tex;\n"
		"uniform bool UseOverbright;\n"
		"uniform vec4 Ps1;\n"
		"varying vec3 AffTex;\n"
		"varying float FogFragCoord;\n"
		"float zbayer2(vec2 a) { a = floor(a); return fract(dot(a, vec2(0.5, a.y * 0.75))); }\n"
		"float zbayer4(vec2 a) { return zbayer2(0.5 * a) * 0.25 + zbayer2(a); }\n"
		"void main()\n"
		"{\n"
		"	vec2 TC = (Ps1.x > 0.5) ? AffTex.xy / AffTex.z : gl_TexCoord[0].xy;\n"
		"	vec4 result = texture2D(Tex, TC);\n"
		"	if (result.a < 0.5) discard;\n"
		"	result *= gl_Color;\n"
		"	if (UseOverbright) result.rgb *= 2.0;\n"
		"	result = clamp(result, 0.0, 1.0);\n"
		"	float fog = gl_Fog.end > 2.0 ? (gl_Fog.end - FogFragCoord) * gl_Fog.scale\n"
		"	                             : exp(-gl_Fog.density * gl_Fog.density * FogFragCoord * FogFragCoord);\n"
		"	result = mix(gl_Fog.color, result, clamp(fog, 0.0, 1.0));\n"
		"	if (Ps1.x > 0.5)\n"
		"		result.rgb = floor(result.rgb * Ps1.w + zbayer4(gl_FragCoord.xy)) / Ps1.w;\n"
		"	result.a = gl_Color.a;\n"
		"	gl_FragColor = result;\n"
		"}\n";

	zs_program = 0;
	if (!gl_glsl_alias_able)
		return;
	if (!qglUniform4fv)
		qglUniform4fv = (zUniform4fv_t) SDL_GL_GetProcAddress ("glUniform4fv");
	if (!qglUniform4fv)
		qglUniform4fv = (zUniform4fv_t) SDL_GL_GetProcAddress ("glUniform4fvARB");
	if (!qglUniform4fv)
		return;
	/* bone palette size from the driver's uniform budget (3 vec4 per bone, keep 32 vec4 for the rest) */
	glGetIntegerv (GL_MAX_VERTEX_UNIFORM_COMPONENTS_ARB, &comps);
	zs_maxgpubones = CLAMP (8, (comps / 4 - 32) / 3, ZSKEL_MAXGPUBONES);

	q_snprintf (vert, sizeof (vert),
		"#version 110\n"
		"uniform vec4 Bones[%d];\n"
		"uniform vec3 ShadeVector;\n"
		"uniform vec4 LightColor;\n"
		"uniform vec4 Ps1;\n"
		"attribute vec3 Pos;\n"
		"attribute vec3 Nrm;\n"
		"attribute vec2 Tc;\n"
		"attribute vec4 BIdx;\n"
		"attribute vec4 BW;\n"
		"varying vec3 AffTex;\n"
		"varying float FogFragCoord;\n"
		"void main()\n"
		"{\n"
		"	ivec4 i = ivec4(BIdx) * 3;\n"
		"	vec4 r0 = Bones[i.x] * BW.x + Bones[i.y] * BW.y + Bones[i.z] * BW.z + Bones[i.w] * BW.w;\n"
		"	vec4 r1 = Bones[i.x+1] * BW.x + Bones[i.y+1] * BW.y + Bones[i.z+1] * BW.z + Bones[i.w+1] * BW.w;\n"
		"	vec4 r2 = Bones[i.x+2] * BW.x + Bones[i.y+2] * BW.y + Bones[i.z+2] * BW.z + Bones[i.w+2] * BW.w;\n"
		"	vec4 p = vec4(Pos, 1.0);\n"
		"	vec3 v = vec3(dot(r0, p), dot(r1, p), dot(r2, p));\n"
		"	vec3 n = normalize(vec3(dot(r0.xyz, Nrm), dot(r1.xyz, Nrm), dot(r2.xyz, Nrm)));\n"
		"	gl_TexCoord[0] = vec4(Tc, 0.0, 1.0);\n"
		"	gl_Position = gl_ModelViewProjectionMatrix * vec4(v, 1.0);\n"
		"	if (Ps1.x > 0.5 && gl_Position.w > 0.0) {\n"
		"		vec2 g = Ps1.yz * 0.5;\n"
		"		gl_Position.xy = floor(gl_Position.xy / gl_Position.w * g + 0.5) / g * gl_Position.w;\n"
		"	}\n"
		"	AffTex = vec3(Tc * gl_Position.w, gl_Position.w);\n"
		"	FogFragCoord = gl_Position.w;\n"
		"	float d = dot(n, ShadeVector);\n"
		"	d = d < 0.0 ? 1.0 + d * (13.0 / 44.0) : 1.0 + d;\n"	/* same shading curve as Quake models */
		"	gl_FrontColor = LightColor * vec4(vec3(d), 1.0);\n"
		"}\n", zs_maxgpubones * 3);

	zs_program = GL_CreateProgram (vert, frag, Q_COUNTOF (bindings), bindings);
	if (zs_program)
	{
		zs_bonesLoc = GL_GetUniformLocation (&zs_program, "Bones");
		zs_shadevecLoc = GL_GetUniformLocation (&zs_program, "ShadeVector");
		zs_lightLoc = GL_GetUniformLocation (&zs_program, "LightColor");
		zs_texLoc = GL_GetUniformLocation (&zs_program, "Tex");
		zs_overbrightLoc = GL_GetUniformLocation (&zs_program, "UseOverbright");
		zs_ps1Loc = GL_GetUniformLocation (&zs_program, "Ps1");
	}
}

static void ZS_Upload (zskel_t *sk)
{
	GL_GenBuffersFunc (1, &sk->vbo);
	GL_BindBuffer (GL_ARRAY_BUFFER, sk->vbo);
	GL_BufferDataFunc (GL_ARRAY_BUFFER, sk->numverts * sizeof (zskelvert_t), sk->verts, GL_STATIC_DRAW);
	GL_GenBuffersFunc (1, &sk->ibo);
	GL_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, sk->ibo);
	GL_BufferDataFunc (GL_ELEMENT_ARRAY_BUFFER, sk->numtris * 3 * sizeof (unsigned int), sk->indexes, GL_STATIC_DRAW);
}

static void ZS_ApplyControllers (const zskel_t *sk, const float ctrl_deg[ZSKEL_MAXCONTROLLERS], float *trs)
{
	int c;
	for (c = 0; c < ZSKEL_MAXCONTROLLERS; c++)
	{
		const zskelctrl_t *ctl = &sk->controllers[c];
		float deg, half_rad, q_ctl[4] = {0, 0, 0, 1}, *q_bone, len;
		if (!ctl->active || ctl->bone < 0 || ctl->bone >= sk->numjoints)
			continue;
		deg = CLAMP (ctl->min_deg, ctrl_deg[c], ctl->max_deg);
		if (fabs (deg) < 1e-4f)
			continue;
		half_rad = deg * (float)(M_PI / 360.0);
		q_ctl[ctl->axis] = sinf (half_rad);
		q_ctl[3] = cosf (half_rad);
		q_bone = trs + ctl->bone * 10 + 3;
		ZS_QuatMul (q_bone, q_ctl, q_bone);
		len = sqrtf (q_bone[0]*q_bone[0] + q_bone[1]*q_bone[1] + q_bone[2]*q_bone[2] + q_bone[3]*q_bone[3]);
		if (len > 0.0f)
		{
			q_bone[0] /= len;
			q_bone[1] /= len;
			q_bone[2] /= len;
			q_bone[3] /= len;
		}
	}
}

static qboolean	zs_mute_events;
static int	zs_stat_events;

/* animation events that make something happen on the client: "sound <file>",
   "muzzleflash" (light at the "muzzle" attachment). Queued while poses are being
   built and run at the start of the next frame (Zero_SkelFlushEvents). */
#define ZS_EVQ	32
static struct { entity_t *e; const zskelevent_t *ev; } zs_evq[ZS_EVQ];
static int zs_evq_n;

static void ZS_QueueEvent (entity_t *e, const zskelevent_t *ev)
{
	if (!e || zs_evq_n >= ZS_EVQ)
		return;
	if (strcmp (ev->name, "muzzleflash") && strcmp (ev->name, "sound"))
		return;
	zs_evq[zs_evq_n].e = e;
	zs_evq[zs_evq_n].ev = ev;
	zs_evq_n++;
}

void Zero_SkelFlushEvents (void)
{
	int i, n = zs_evq_n;
	zs_evq_n = 0;
	for (i = 0; i < n; i++)
	{
		entity_t		*e = zs_evq[i].e;
		const zskelevent_t	*ev = zs_evq[i].ev;
		qboolean		view = (e == &cl.viewent);
		if (!e->model || e->model->type != mod_skel)
			continue;
		if (!strcmp (ev->name, "sound") && ev->param[0])
		{
			sfx_t	*sfx = S_PrecacheSound (ev->param);
			int	num = view ? cl.viewentity : (int) (e - cl_entities);
			if (!sfx)
				continue;
			if (num < 0 || num >= cl.num_entities)
				num = 0;
			/* the view model's sounds are the player's own: no distance falloff */
			S_StartSound (num, view ? 7 : 0, sfx, view ? cl_entities[cl.viewentity].origin : e->origin, 1, view ? 0 : 1);
		}
		else if (!strcmp (ev->name, "muzzleflash"))
		{
			vec3_t		org, f, r, u;
			dlight_t	*dl;
			if (!Zero_SkelAttachmentWorld (e, "muzzle", org, f, r, u))
				VectorCopy (e->origin, org);
			dl = CL_AllocDlight (view ? -1 : (int) (e - cl_entities));
			VectorCopy (org, dl->origin);
			/* very wide, dim and fading: brightness falls off linearly with the distance, so
			   a large radius with a low colour reaches the far wall of a room without a hot
			   spot on the ceiling above the gun. No minlight: that cutoff is a hard edge */
			dl->radius = (view ? 900 : 450) + (rand () & 31);
			dl->decay = view ? 3600 : 1800;
			dl->die = cl.time + 0.15;
			dl->color[0] = 0.108f; dl->color[1] = 0.087f; dl->color[2] = 0.054f;
		}
	}
}

static void ZS_FireAnimEvents (entity_t *ent, const zskel_t *sk, int seq, double t0, double t1)
{
	const zskelanim_t	*a;
	double			fps, duration;
	int			i;

	if (!sk->numevents || seq < 0 || seq >= sk->numanims || t1 <= t0)
		return;
	a = &sk->anims[seq];
	fps = (a->fps > 0.0f) ? (double) a->fps : 10.0;
	duration = (double) a->num / fps;
	if (duration <= 0.0)
		return;

	for (i = 0; i < sk->numevents; i++)
	{
		const zskelevent_t *ev = &sk->events[i];
		double ev_time;
		if (ev->seq != seq)
			continue;
		ev_time = (double) ev->frame / fps;
		if (!a->loop)
		{
			if ((ev_time > t0 && ev_time <= t1) || (t0 == 0.0 && ev->frame == 0 && t1 > 0.0))
			{
				zs_stat_events++;
				ZS_QueueEvent (ent, ev);
				if (!zs_mute_events)
				{
					if (ev->param[0])
						Con_DPrintf ("%s %s\n", ev->name, ev->param);
					else
						Con_DPrintf ("%s\n", ev->name);
				}
			}
		}
		else
		{
			double c_start = floor (t0 / duration);
			double c_end = floor (t1 / duration);
			int c, max_loops = 8;
			if (c_end - c_start > max_loops)
				c_start = c_end - max_loops;
			for (c = (int) c_start; c <= (int) c_end; c++)
			{
				double occ = c * duration + ev_time;
				if ((occ > t0 && occ <= t1) || (t0 == 0.0 && c == 0 && ev->frame == 0 && t1 > 0.0))
				{
					zs_stat_events++;
					ZS_QueueEvent (ent, ev);
					if (!zs_mute_events)
					{
						if (ev->param[0])
							Con_DPrintf ("%s %s\n", ev->name, ev->param);
						else
							Con_DPrintf ("%s\n", ev->name);
					}
				}
			}
		}
	}
}

/* skinning matrices for the entity's current animation state, with a cross-fade
   from the previous sequence (state kept in the entity, render side only) */
cvar_t	z_skel_lib = {"z_skel_lib", "1", CVAR_NONE, 0.0f, NULL, NULL, NULL};	/* 1 = poses from zero_skel, 0 = engine evaluator (for A/B checks) */

/* pose through zero_skel: eval, cross-fade, controllers, matrices. Returns false on any library error */
static qboolean ZS_LibPose (entity_t *e, zskel_t *sk, double t, float fade, float (*model)[12], float (*skin)[12])
{
	static zskel_pose_t	cur[ZSKEL_MAX_BONES], prev[ZSKEL_MAX_BONES];
	static zskel_mat34_t	mm[ZSKEL_MAX_BONES], sm[ZSKEL_MAX_BONES];
	zskel_model_t		*zm = sk->zm;
	int			c, j;

	if (zskel_eval_pose (zm, e->z_skel_seq, t, cur) != ZSKEL_OK)
		return false;
	if (e->z_skel_prevseq >= 0 && fade < 1)
	{
		if (zskel_eval_pose (zm, e->z_skel_prevseq, e->z_skel_prevtime, prev) != ZSKEL_OK
		 || zskel_blend (zm, prev, cur, fade, cur) != ZSKEL_OK)
			return false;
	}
	for (c = 0; c < 4; c++)
		if (zm->controllers[c].enabled)
			zskel_apply_controller (zm, c, e->z_skel_ctrl[c], cur);
	if (zskel_build_matrices (zm, cur, mm, skin ? sm : NULL) != ZSKEL_OK)
		return false;
	for (j = 0; j < zm->num_bones; j++)
	{
		memcpy (model[j], mm[j].m, sizeof (float[12]));
		if (skin)
			memcpy (skin[j], sm[j].m, sizeof (float[12]));
	}
	return true;
}

static void ZS_EvalPoseAtTime (entity_t *e, zskel_t *sk, double t, float fade, float (*model)[12], float (*skin)[12])
{
	static float	cur[ZSKEL_MAXBONES * 10], prev[ZSKEL_MAXBONES * 10];
	float		local[12];
	int		j;

	if (sk->zm && z_skel_lib.value && ZS_LibPose (e, sk, t, fade, model, skin))
		return;
	ZS_EvalAnim (sk, e->z_skel_seq, t, cur);
	if (e->z_skel_prevseq >= 0 && fade < 1)
	{
		ZS_EvalAnim (sk, e->z_skel_prevseq, e->z_skel_prevtime, prev);
		for (j = 0; j < sk->numjoints; j++)
			ZS_LerpTRS (prev + j*10, cur + j*10, fade, cur + j*10);
	}
	ZS_ApplyControllers (sk, e->z_skel_ctrl, cur);
	for (j = 0; j < sk->numjoints; j++)
	{
		ZS_Matrix (cur + j*10, cur + j*10 + 3, cur + j*10 + 7, local);
		if (sk->joints[j].parent >= 0)
			ZS_Mul (model[sk->joints[j].parent], local, model[j]);
		else
			memcpy (model[j], local, sizeof (local));
		if (skin)
			ZS_Mul (model[j], sk->invbind[j], skin[j]);
	}
}

static void ZS_EntityPose (entity_t *e, zskel_t *sk, float (*model)[12], float (*skin)[12], qboolean fire_events)
{
	double	t, t0;
	float	fade;

	if (e->z_skel_model != e->model)
	{
		e->z_skel_model = e->model;
		e->z_skel_seq = e->frame;
		e->z_skel_prevseq = -1;
		e->z_skel_start = cl.time;
		e->z_skel_evtime = 0.0;
	}
	else if (e->frame != e->z_skel_seq)
	{
		e->z_skel_prevseq = e->z_skel_seq;
		e->z_skel_prevtime = cl.time - e->z_skel_start;	/* freeze the old sequence where it was */
		e->z_skel_seq = e->frame;
		e->z_skel_start = cl.time;
		e->z_skel_evtime = 0.0;
	}
	t = cl.time - e->z_skel_start;
	if (t < 0.0)
	{
		e->z_skel_start = cl.time;
		e->z_skel_evtime = 0.0;
		t = 0.0;
	}
	if (fire_events && t > e->z_skel_evtime)
	{
		t0 = e->z_skel_evtime;
		e->z_skel_evtime = t;
		ZS_FireAnimEvents (e, sk, e->z_skel_seq, t0, t);
	}
	t = ZS_HoldTime (t);
	fade = z_skel_fade.value > 0 ? (float)(t / z_skel_fade.value) : 1;
	ZS_EvalPoseAtTime (e, sk, t, fade, model, skin);
}

/* ---------------------------------------------------------------- crowd optimization: Animation LOD & Shared Poses */

/* Per-entity LOD pose cache: <= 64 bones x 12 floats x 2 per entity, keyed by (entity_t *, qmodel_t *) */
#define ZSKEL_LODCACHE_SIZE	512	/* power of 2 */
#define ZSKEL_SHARE_SIZE	128	/* power of 2, per-frame shared pose table */

typedef struct
{
	const entity_t	*ent;
	const qmodel_t	*model;
	int		last_seq;
	int		last_frame;
	qboolean	valid;
	float		model_mats[ZSKEL_MAXGPUBONES][12];
	float		skin_mats[ZSKEL_MAXGPUBONES][12];
} zskel_lodcache_t;

typedef struct
{
	int		framecount;
	const qmodel_t	*model;
	int		seq;
	float		ctrl[ZSKEL_MAXCONTROLLERS];
	double		anim_time;
	float		model_mats[ZSKEL_MAXGPUBONES][12];
	float		skin_mats[ZSKEL_MAXGPUBONES][12];
} zskel_share_t;

static zskel_lodcache_t	zs_lodcache[ZSKEL_LODCACHE_SIZE];
static zskel_share_t	zs_share_table[ZSKEL_SHARE_SIZE];
static const qmodel_t	*zs_cache_worldmodel;
static int		zs_cache_mapserial;	/* host_mapserial: the pointer alone can repeat across maps */
static const entity_t	*zs_cache_entities;

/* Per-frame / benchmark telemetry counters */
static qboolean	zs_bench_timing;
static double	zs_stat_pose_sec;
static int	zs_stat_drawn;
static int	zs_stat_eval;
static int	zs_stat_skipped;
static int	zs_stat_shared;

/* the zero_skel model behind a skeletal qmodel (server-side poses, hitboxes) */
zskel_model_t *Zero_SkelLibModel (qmodel_t *m)
{
	if (!m || m->type != mod_skel || !m->skel)
		return NULL;
	return ((zskel_t *) m->skel)->zm;
}

/* triangles and bones of a skeletal model (z_budget) */
qboolean Zero_SkelModelStats (qmodel_t *m, int *tris, int *bones)
{
	zskel_t *sk;
	if (!m || m->type != mod_skel || !m->skel)
		return false;
	sk = (zskel_t *) m->skel;
	*tris = sk->numtris;
	*bones = sk->numjoints;
	return true;
}

static void ZR_Clear (void);
static void ZS_VCacheClear (void);
void Zero_SkelClearCache (void)
{
	ZR_Clear ();
	ZS_VCacheClear ();
	memset (zs_lodcache, 0, sizeof (zs_lodcache));
	memset (zs_share_table, 0, sizeof (zs_share_table));
	zs_evq_n = 0;	/* queued events point into cl_entities and the model: both end with the map */
	zs_cache_worldmodel = cl.worldmodel;
	zs_cache_mapserial = host_mapserial;
	zs_cache_entities = cl_entities;
}

static void ZS_GetAnimLODDists (float *out_near, float *out_far)
{
	static char	cached_str[64];
	static float	cached_near = 600.0f, cached_far = 1400.0f;

	if (strcmp (cached_str, z_skel_animlod_dist.string))
	{
		float dn = 600.0f, df = 1400.0f;
		q_strlcpy (cached_str, z_skel_animlod_dist.string, sizeof (cached_str));
		if (sscanf (cached_str, "%f %f", &dn, &df) < 2)
		{
			dn = 600.0f;
			df = 1400.0f;
		}
		if (dn < 0.0f)
			dn = 0.0f;
		if (df < dn)
			df = dn;
		cached_near = dn;
		cached_far = df;
	}
	*out_near = cached_near;
	*out_far = cached_far;
}

static zskel_lodcache_t *ZS_FindLODCacheSlot (const entity_t *e, const qmodel_t *m)
{
	uintptr_t	h = ((uintptr_t) e >> 4) ^ ((uintptr_t) m >> 4) ^ ((uintptr_t) e >> 13);
	unsigned int	idx, probe;
	zskel_lodcache_t *stale = NULL;

	h ^= h >> 16;
	h *= 0x7feb352du;
	h ^= h >> 15;
	idx = (unsigned int) h & (ZSKEL_LODCACHE_SIZE - 1);

	for (probe = 0; probe < ZSKEL_LODCACHE_SIZE; probe++)
	{
		zskel_lodcache_t *slot = &zs_lodcache[(idx + probe) & (ZSKEL_LODCACHE_SIZE - 1)];
		if (slot->ent == e)
		{
			if (slot->model != m)
			{
				slot->model = m;
				slot->valid = false;
			}
			return slot;
		}
		if (!slot->ent)
		{
			slot->ent = e;
			slot->model = m;
			slot->valid = false;
			return slot;
		}
		if (!stale && (r_framecount - slot->last_frame) > 8)
			stale = slot;
	}
	if (stale)
	{
		stale->ent = e;
		stale->model = m;
		stale->valid = false;
		return stale;
	}
	return NULL;
}

static qboolean ZS_SameControllers (const zskel_t *sk, const float a[ZSKEL_MAXCONTROLLERS], const float b[ZSKEL_MAXCONTROLLERS])
{
	int c;
	for (c = 0; c < ZSKEL_MAXCONTROLLERS; c++)
	{
		if (!sk->controllers[c].active)
			continue;
		if (fabsf (a[c] - b[c]) > 0.01f)
			return false;
	}
	return true;
}

static double ZS_EffectiveAnimTime (const zskel_t *sk, int seq, double t, double *out_loop_dur)
{
	const zskelanim_t	*a;
	double			fps, dur, t_eff;

	*out_loop_dur = 0.0;
	if (seq < 0 || seq >= sk->numanims)
		return 0.0;
	a = &sk->anims[seq];
	fps = (a->fps > 0.0f) ? (double) a->fps : 10.0;
	dur = (a->num > 0) ? ((double) a->num / fps) : 0.0;
	if (dur <= 0.0)
		return 0.0;
	if (a->loop)
	{
		*out_loop_dur = dur;
		t_eff = fmod (t, dur);
		if (t_eff < 0.0)
			t_eff += dur;
		return t_eff;
	}
	return (t > dur) ? dur : t;
}

static qboolean ZS_AnimTimeClose (double a, double b, double loop_dur)
{
	double diff = fabs (a - b);
	if (diff < (1.0 / 60.0))
		return true;
	if (loop_dur > 0.0 && (loop_dur - diff) < (1.0 / 60.0))
		return true;
	return false;
}

static zskel_share_t *ZS_FindOrInsertShareSlot (const qmodel_t *m, const zskel_t *sk, int seq,
						const float ctrl[ZSKEL_MAXCONTROLLERS],
						double t_eff, double loop_dur, qboolean *out_hit)
{
	uintptr_t	h = ((uintptr_t) m >> 4) ^ ((uintptr_t)(unsigned int) seq * 2654435761u);
	unsigned int	idx, probe;
	int		c;

	for (c = 0; c < ZSKEL_MAXCONTROLLERS; c++)
		if (sk->controllers[c].active)
			h ^= (uintptr_t)((int) floorf (ctrl[c] * 10.0f + 0.5f) * (c + 1) * 73856093);
	h ^= h >> 15;
	idx = (unsigned int) h & (ZSKEL_SHARE_SIZE - 1);

	*out_hit = false;
	for (probe = 0; probe < ZSKEL_SHARE_SIZE; probe++)
	{
		zskel_share_t *slot = &zs_share_table[(idx + probe) & (ZSKEL_SHARE_SIZE - 1)];
		if (slot->framecount != r_framecount)
			return slot;	/* free slot for this frame */
		if (slot->model == m && slot->seq == seq &&
		    ZS_SameControllers (sk, slot->ctrl, ctrl) &&
		    ZS_AnimTimeClose (slot->anim_time, t_eff, loop_dur))
		{
			*out_hit = true;
			return slot;
		}
	}
	return NULL;
}

static void ZS_DrawEntityPose (entity_t *e, zskel_t *sk, float (*model)[12], float (*skin)[12])
{
	double			t, t0, t_pose_start = 0.0;
	float			fade;
	qboolean		seq_changed = false, fading;
	size_t			mat_bytes;
	zskel_lodcache_t	*lod_slot = NULL;

	if (cl.worldmodel != zs_cache_worldmodel || host_mapserial != zs_cache_mapserial || cl_entities != zs_cache_entities)
		Zero_SkelClearCache ();

	if (zs_bench_timing)
		t_pose_start = Sys_DoubleTime ();

	/* When both optimizations are disabled, preserve the exact original execution path bit-for-bit */
	if (!z_skel_animlod.value && !z_skel_share.value)
	{
		ZS_EntityPose (e, sk, model, skin, true);
		zs_stat_eval++;
		if (zs_bench_timing)
			zs_stat_pose_sec += Sys_DoubleTime () - t_pose_start;
		return;
	}

	/* 1. Advance sequence state and fire animation events EVERY frame (unaffected by LOD/share) */
	if (e->z_skel_model != e->model)
	{
		e->z_skel_model = e->model;
		e->z_skel_seq = e->frame;
		e->z_skel_prevseq = -1;
		e->z_skel_start = cl.time;
		e->z_skel_evtime = 0.0;
		seq_changed = true;
	}
	else if (e->frame != e->z_skel_seq)
	{
		e->z_skel_prevseq = e->z_skel_seq;
		e->z_skel_prevtime = cl.time - e->z_skel_start;
		e->z_skel_seq = e->frame;
		e->z_skel_start = cl.time;
		e->z_skel_evtime = 0.0;
		seq_changed = true;
	}
	t = cl.time - e->z_skel_start;
	if (t < 0.0)
	{
		e->z_skel_start = cl.time;
		e->z_skel_evtime = 0.0;
		t = 0.0;
	}
	if (t > e->z_skel_evtime)
	{
		t0 = e->z_skel_evtime;
		e->z_skel_evtime = t;
		ZS_FireAnimEvents (e, sk, e->z_skel_seq, t0, t);
	}
	t = ZS_HoldTime (t);

	fade = z_skel_fade.value > 0 ? (float)(t / z_skel_fade.value) : 1.0f;
	fading = (e->z_skel_prevseq >= 0 && fade < 1.0f);

	if (sk->numjoints > ZSKEL_MAXGPUBONES)
	{
		ZS_EvalPoseAtTime (e, sk, t, fade, model, skin);
		zs_stat_eval++;
		if (zs_bench_timing)
			zs_stat_pose_sec += Sys_DoubleTime () - t_pose_start;
		return;
	}

	mat_bytes = (size_t) sk->numjoints * sizeof (float[12]);

	/* 2. Animation LOD: near = every frame, mid = every 2 frames, far = every 4 frames */
	if (z_skel_animlod.value)
	{
		vec3_t		diff;
		float		dist_sq, near_d, far_d;
		int		step = 1;
		unsigned int	lod_phase;

		lod_slot = ZS_FindLODCacheSlot (e, e->model);
		ZS_GetAnimLODDists (&near_d, &far_d);
		VectorSubtract (e->origin, r_refdef.vieworg, diff);
		dist_sq = DotProduct (diff, diff);
		if (dist_sq >= far_d * far_d)
			step = 4;
		else if (dist_sq >= near_d * near_d)
			step = 2;

		/* When pose sharing is active, align LOD update frames by sequence so entities
		   in the same sequence wake up together and can share poses; otherwise stagger by entity */
		if (z_skel_share.value)
			lod_phase = (unsigned int) e->z_skel_seq;
		else
			lod_phase = (unsigned int)((uintptr_t) e >> 6) + (unsigned int) e->z_skel_seq;

		if (step > 1 && !seq_changed && lod_slot && lod_slot->valid &&
		    lod_slot->last_seq == e->z_skel_seq &&
		    (r_framecount - lod_slot->last_frame) >= 0 &&
		    (r_framecount - lod_slot->last_frame) < step * 2)
		{
			if (lod_slot->last_frame == r_framecount ||
			    (((unsigned int) r_framecount + lod_phase) & (unsigned int)(step - 1)) != 0)
			{
				memcpy (model, lod_slot->model_mats, mat_bytes);
				if (skin)
					memcpy (skin, lod_slot->skin_mats, mat_bytes);
				zs_stat_skipped++;
				if (zs_bench_timing)
					zs_stat_pose_sec += Sys_DoubleTime () - t_pose_start;
				return;
			}
		}
	}

	/* 3. Shared Poses: reuse pose if same model + seq + controllers + |dt| < 1/60s and not fading */
	if (z_skel_share.value && !fading && skin)
	{
		double		loop_dur = 0.0;
		double		t_eff = ZS_EffectiveAnimTime (sk, e->z_skel_seq, t, &loop_dur);
		qboolean	hit = false;
		zskel_share_t	*sh_slot = ZS_FindOrInsertShareSlot (e->model, sk, e->z_skel_seq,
								      e->z_skel_ctrl, t_eff, loop_dur, &hit);
		if (hit && sh_slot)
		{
			memcpy (model, sh_slot->model_mats, mat_bytes);
			memcpy (skin, sh_slot->skin_mats, mat_bytes);
			if (lod_slot)
			{
				memcpy (lod_slot->model_mats, model, mat_bytes);
				memcpy (lod_slot->skin_mats, skin, mat_bytes);
				lod_slot->last_seq = e->z_skel_seq;
				lod_slot->last_frame = r_framecount;
				lod_slot->valid = true;
			}
			zs_stat_shared++;
			if (zs_bench_timing)
				zs_stat_pose_sec += Sys_DoubleTime () - t_pose_start;
			return;
		}

		/* Evaluate and populate both the per-frame share slot and per-entity LOD slot */
		ZS_EvalPoseAtTime (e, sk, t, fade, model, skin);
		zs_stat_eval++;
		if (sh_slot)
		{
			sh_slot->framecount = r_framecount;
			sh_slot->model = e->model;
			sh_slot->seq = e->z_skel_seq;
			memcpy (sh_slot->ctrl, e->z_skel_ctrl, sizeof (sh_slot->ctrl));
			sh_slot->anim_time = t_eff;
			memcpy (sh_slot->model_mats, model, mat_bytes);
			memcpy (sh_slot->skin_mats, skin, mat_bytes);
		}
		if (lod_slot)
		{
			memcpy (lod_slot->model_mats, model, mat_bytes);
			memcpy (lod_slot->skin_mats, skin, mat_bytes);
			lod_slot->last_seq = e->z_skel_seq;
			lod_slot->last_frame = r_framecount;
			lod_slot->valid = true;
		}
		if (zs_bench_timing)
			zs_stat_pose_sec += Sys_DoubleTime () - t_pose_start;
		return;
	}

	/* 4. Standard evaluation (with LOD cache update if enabled) */
	ZS_EvalPoseAtTime (e, sk, t, fade, model, skin);
	zs_stat_eval++;
	if (lod_slot && skin)
	{
		memcpy (lod_slot->model_mats, model, mat_bytes);
		memcpy (lod_slot->skin_mats, skin, mat_bytes);
		lod_slot->last_seq = e->z_skel_seq;
		lod_slot->last_frame = r_framecount;
		lod_slot->valid = true;
	}
	if (zs_bench_timing)
		zs_stat_pose_sec += Sys_DoubleTime () - t_pose_start;
}

/* ---------------------------------------------------------------- world-space attachments & hitboxes */

/* Builds the 3x4 Entity-to-World matrix matching R_RotateForEntity (origin, angles, scale). */
static void ZS_EntityWorldMatrix (const entity_t *e, float out[12])
{
	vec3_t	ang, fwd, right, up;
	float	s = ENTSCALE_DECODE (e->scale);

	ang[0] = -e->angles[0];
	ang[1] = e->angles[1];
	ang[2] = e->angles[2];
	AngleVectors (ang, fwd, right, up);
	/* In Quake, AngleVectors returns right pointing along -Y; entity local +Y is -right. */
	out[0] = fwd[0] * s;	out[1] = -right[0] * s;	out[2]  = up[0] * s;	out[3]  = e->origin[0];
	out[4] = fwd[1] * s;	out[5] = -right[1] * s;	out[6]  = up[1] * s;	out[7]  = e->origin[1];
	out[8] = fwd[2] * s;	out[9] = -right[2] * s;	out[10] = up[2] * s;	out[11] = e->origin[2];
}

static qboolean ZS_AttachmentWorldFromModel (const entity_t *e, const zskel_t *sk, const float model[][12],
					     int idx, vec3_t out_origin, vec3_t out_axes[3])
{
	const zskelattach_t	*att;
	float			ent_world[12], bone_world[12];
	int			i, j;

	if (!e || !sk || idx < 0 || idx >= sk->numattachments)
		return false;
	att = &sk->attachments[idx];
	if (att->bone < 0 || att->bone >= sk->numjoints)
		return false;

	ZS_EntityWorldMatrix (e, ent_world);
	ZS_Mul (ent_world, model[att->bone], bone_world);
	if (out_origin)
		ZS_TransformPoint (bone_world, att->offset, out_origin);
	if (out_axes)
	{
		for (i = 0; i < 3; i++)
			for (j = 0; j < 3; j++)
				out_axes[i][j] = bone_world[j * 4 + i];
	}
	return true;
}

static qboolean ZS_HitboxWorldFromModel (const entity_t *e, const zskel_t *sk, const float model[][12],
					 int idx, int *out_group, vec3_t out_center,
					 vec3_t out_half_axis[3], vec3_t out_corners[8],
					 vec3_t out_aabb_mins, vec3_t out_aabb_maxs)
{
	const zskelhitbox_t	*hb;
	float			ent_world[12], bone_world[12];
	vec3_t			local_center, half_ext, world_center, corners[8];
	int			i, j;

	if (!e || !sk || idx < 0 || idx >= sk->numhitboxes)
		return false;
	hb = &sk->hitboxes[idx];
	if (hb->bone < 0 || hb->bone >= sk->numjoints)
		return false;

	ZS_EntityWorldMatrix (e, ent_world);
	ZS_Mul (ent_world, model[hb->bone], bone_world);

	for (i = 0; i < 3; i++)
	{
		local_center[i] = 0.5f * (hb->mins[i] + hb->maxs[i]);
		half_ext[i] = 0.5f * (hb->maxs[i] - hb->mins[i]);
	}
	ZS_TransformPoint (bone_world, local_center, world_center);

	if (out_group)
		*out_group = hb->group;
	if (out_center)
		VectorCopy (world_center, out_center);
	if (out_half_axis)
	{
		for (i = 0; i < 3; i++)
			for (j = 0; j < 3; j++)
				out_half_axis[i][j] = bone_world[j * 4 + i] * half_ext[i];
	}

	for (i = 0; i < 8; i++)
	{
		vec3_t c_local;
		for (j = 0; j < 3; j++)
			c_local[j] = (i & (1 << j)) ? hb->maxs[j] : hb->mins[j];
		ZS_TransformPoint (bone_world, c_local, corners[i]);
		if (out_corners)
			VectorCopy (corners[i], out_corners[i]);
	}

	if (out_aabb_mins && out_aabb_maxs)
	{
		VectorCopy (corners[0], out_aabb_mins);
		VectorCopy (corners[0], out_aabb_maxs);
		for (i = 1; i < 8; i++)
		{
			for (j = 0; j < 3; j++)
			{
				out_aabb_mins[j] = q_min (out_aabb_mins[j], corners[i][j]);
				out_aabb_maxs[j] = q_max (out_aabb_maxs[j], corners[i][j]);
			}
		}
	}
	return true;
}

int Zero_SkelNumAttachments (const entity_t *e)
{
	if (!e || !e->model || e->model->type != mod_skel || !e->model->skel)
		return 0;
	return ((const zskel_t *) e->model->skel)->numattachments;
}

int Zero_SkelNumHitboxes (const entity_t *e)
{
	if (!e || !e->model || e->model->type != mod_skel || !e->model->skel)
		return 0;
	return ((const zskel_t *) e->model->skel)->numhitboxes;
}

qboolean Zero_SkelAttachmentIndexWorld (entity_t *e, int idx, vec3_t out_origin, vec3_t out_axes[3])
{
	zskel_t	*sk;
	float	model[ZSKEL_MAXBONES][12];

	if (!e || !e->model || e->model->type != mod_skel || !e->model->skel)
		return false;
	sk = (zskel_t *) e->model->skel;
	if (!sk->numjoints)
		return false;
	ZS_EntityPose (e, sk, model, NULL, false);
	return ZS_AttachmentWorldFromModel (e, sk, model, idx, out_origin, out_axes);
}

qboolean Zero_SkelAttachmentWorld (entity_t *e, const char *name, vec3_t out_origin,
				   vec3_t out_forward, vec3_t out_right, vec3_t out_up)
{
	zskel_t	*sk;
	vec3_t	axes[3];
	int	i;

	if (!e || !name || !e->model || e->model->type != mod_skel || !e->model->skel)
		return false;
	sk = (zskel_t *) e->model->skel;
	for (i = 0; i < sk->numattachments; i++)
	{
		if (!strcmp (sk->attachments[i].name, name))
		{
			if (!Zero_SkelAttachmentIndexWorld (e, i, out_origin, axes))
				return false;
			if (out_forward) VectorCopy (axes[0], out_forward);
			if (out_right)   VectorCopy (axes[1], out_right);
			if (out_up)      VectorCopy (axes[2], out_up);
			return true;
		}
	}
	return false;
}

qboolean Zero_SkelHitboxWorld (entity_t *e, int idx, int *out_group, vec3_t out_center,
			       vec3_t out_half_axis[3], vec3_t out_corners[8],
			       vec3_t out_aabb_mins, vec3_t out_aabb_maxs)
{
	zskel_t	*sk;
	float	model[ZSKEL_MAXBONES][12];

	if (!e || !e->model || e->model->type != mod_skel || !e->model->skel)
		return false;
	sk = (zskel_t *) e->model->skel;
	if (!sk->numjoints)
		return false;
	ZS_EntityPose (e, sk, model, NULL, false);
	return ZS_HitboxWorldFromModel (e, sk, model, idx, out_group, out_center,
					out_half_axis, out_corners, out_aabb_mins, out_aabb_maxs);
}

/* ---------------------------------------------------------------- debug overlay (z_skel_debug 1) */

static void ZS_DrawDebug (entity_t *e, const zskel_t *sk, const float model[][12])
{
	static const int box_edges[12][2] = {
		{0,1}, {2,3}, {4,5}, {6,7},
		{0,2}, {1,3}, {4,6}, {5,7},
		{0,4}, {1,5}, {2,6}, {3,7}
	};
	float	ent_world[12];
	vec3_t	bone_world_pos[ZSKEL_MAXBONES];
	int	i, k;

	ZS_EntityWorldMatrix (e, ent_world);
	for (i = 0; i < sk->numjoints; i++)
	{
		vec3_t local_pos = { model[i][3], model[i][7], model[i][11] };
		ZS_TransformPoint (ent_world, local_pos, bone_world_pos[i]);
	}

	GL_DisableMultitexture ();
	glDisable (GL_TEXTURE_2D);
	glDisable (GL_DEPTH_TEST);

	/* 1. Bones as lines (GL_LINES) */
	glColor3f (0.2f, 0.95f, 1.0f);
	glBegin (GL_LINES);
	for (i = 0; i < sk->numjoints; i++)
	{
		int p = sk->joints[i].parent;
		if (p >= 0 && p < sk->numjoints)
		{
			glVertex3fv (bone_world_pos[p]);
			glVertex3fv (bone_world_pos[i]);
		}
		else
		{
			vec3_t tip_local = { model[i][3] + model[i][0] * 2.0f,
					     model[i][7] + model[i][4] * 2.0f,
					     model[i][11] + model[i][8] * 2.0f };
			vec3_t tip_world;
			ZS_TransformPoint (ent_world, tip_local, tip_world);
			glVertex3fv (bone_world_pos[i]);
			glVertex3fv (tip_world);
		}
	}
	glEnd ();

	/* 2. Attachments as points (GL_POINTS) */
	if (sk->numattachments > 0)
	{
		glPointSize (6.0f);
		glColor3f (0.15f, 1.0f, 0.25f);
		glBegin (GL_POINTS);
		for (i = 0; i < sk->numattachments; i++)
		{
			vec3_t att_org;
			if (ZS_AttachmentWorldFromModel (e, sk, model, i, att_org, NULL))
				glVertex3fv (att_org);
		}
		glEnd ();
		glPointSize (1.0f);
	}

	/* 3. Hitboxes as wireframe (GL_LINES) */
	if (sk->numhitboxes > 0)
	{
		glBegin (GL_LINES);
		for (i = 0; i < sk->numhitboxes; i++)
		{
			vec3_t	corners[8];
			int	group = 0;
			if (!ZS_HitboxWorldFromModel (e, sk, model, i, &group, NULL, NULL, corners, NULL, NULL))
				continue;
			if (group == 1)
				glColor3f (1.0f, 0.25f, 0.25f);	/* head: red */
			else if (group == 2)
				glColor3f (1.0f, 0.85f, 0.15f);	/* torso: yellow */
			else
				glColor3f (1.0f, 0.55f, 0.15f);	/* limbs/other: orange */

			for (k = 0; k < 12; k++)
			{
				glVertex3fv (corners[box_edges[k][0]]);
				glVertex3fv (corners[box_edges[k][1]]);
			}
		}
		glEnd ();
	}

	glColor3f (1.0f, 1.0f, 1.0f);
	glEnable (GL_DEPTH_TEST);
	glEnable (GL_TEXTURE_2D);
}

/* CPU skinning + fixed-function drawing: the path for old or weak GL drivers.
   Same shading curve as the shader; fog comes from the fixed-function state.

   Overbright: the shader multiplies texture * light and doubles the product. A vertex
   colour cannot go above 1, so doubling the light first (as this code used to) flattened
   and darkened the model. The colour now carries the plain light and the doubling happens
   after the texture: with texture combiners in the same pass (RGB_SCALE 2), without them
   as a second additive pass (opaque models only; a blended model stays at 1x). */
static qboolean ZS_MeshVisible (const entity_t *e, const zskel_t *sk, int mesh);
/* skinned vertices kept per entity for the cheap path: a pose that did not change is not skinned again */
#define ZS_VCACHE	16
typedef struct
{
	const entity_t	*ent;
	const zskel_t	*sk;
	int		cap, matcap, last_frame;
	qboolean	xyz_valid, rgba_valid;
	float		*xyz;
	byte		*rgba;
	float		*mats;
	float		light[7];	/* light colour, shade vector, alpha */
} zs_vcache_t;
static zs_vcache_t	zs_vcache[ZS_VCACHE + 1];	/* the last slot is the uncached scratch buffer */
static int		zs_stat_vhit, zs_stat_vmiss;
/* where the time of a CPU-skinned model goes; filled only while z_benchstages runs */
static double		zs_t_pose, zs_t_skin, zs_t_gl, zs_t_mark;
static int		zs_t_calls, zs_t_verts, zs_t_tris, zs_t_bones;

static void ZS_VCacheClear (void)
{
	int i;
	for (i = 0; i <= ZS_VCACHE; i++)
	{
		zs_vcache[i].ent = NULL;
		zs_vcache[i].sk = NULL;
		zs_vcache[i].xyz_valid = zs_vcache[i].rgba_valid = false;
	}
}

static zs_vcache_t *ZS_VCacheSlot (const entity_t *e, const zskel_t *sk, int nj, qboolean cached)
{
	zs_vcache_t	*c = &zs_vcache[ZS_VCACHE];
	int		i;

	if (cached && e)
	{
		zs_vcache_t *old = NULL, *empty = NULL;
		for (i = 0; i < ZS_VCACHE; i++)
		{
			if (zs_vcache[i].ent == e)
				break;
			if (!zs_vcache[i].ent)
			{
				if (!empty)
					empty = &zs_vcache[i];
			}
			else if (!old || zs_vcache[i].last_frame < old->last_frame)
				old = &zs_vcache[i];
		}
		c = i < ZS_VCACHE ? &zs_vcache[i] : (empty ? empty : old);
		if (c->ent != e || c->sk != sk)
			c->xyz_valid = c->rgba_valid = false;
		c->ent = e;
		c->last_frame = r_framecount;
	}
	else
		c->xyz_valid = c->rgba_valid = false;
	c->sk = sk;
	if (sk->numverts > c->cap)
	{
		c->cap = sk->numverts + 256;
		c->xyz = (float *) realloc (c->xyz, c->cap * 3 * sizeof (float));
		c->rgba = (byte *) realloc (c->rgba, c->cap * 4);
		c->xyz_valid = c->rgba_valid = false;
	}
	if (nj > c->matcap)
	{
		c->matcap = nj;
		c->mats = (float *) realloc (c->mats, nj * 12 * sizeof (float));
		c->xyz_valid = c->rgba_valid = false;
	}
	if (!c->xyz || !c->rgba || !c->mats)
		Sys_Error ("ZS_DrawCPU: out of memory");
	return c;
}

/*
PS1 look without shaders: the vertex wobble. The skinned vertices are taken into eye space here and
snapped to the low-resolution pixel grid, as the shader version does; the caller then draws them with
an identity modelview, so fog and depth stay right. Vertices at or behind the eye are left alone.
*/
extern cvar_t	z_ps1_res;
static float *ZS_PS1Snap (const float *xyz, int numverts)
{
	static float	*out;
	static int	cap;
	float		mv[16], pr[16], gw, gh;
	int		i;

	if (numverts > cap)
	{
		cap = numverts + 256;
		out = (float *) realloc (out, cap * 3 * sizeof (float));
		if (!out)
			Sys_Error ("ZS_PS1Snap: out of memory");
	}
	glGetFloatv (GL_MODELVIEW_MATRIX, mv);
	glGetFloatv (GL_PROJECTION_MATRIX, pr);
	gh = CLAMP (60.0f, z_ps1_res.value, 2160.0f) * 0.5f;
	gw = gh * (r_refdef.vrect.height > 0 ? (float) r_refdef.vrect.width / r_refdef.vrect.height : 1.333f);
	for (i = 0; i < numverts; i++)
	{
		const float	*v = xyz + i * 3;
		float	ex = mv[0]*v[0] + mv[4]*v[1] + mv[8]*v[2] + mv[12];
		float	ey = mv[1]*v[0] + mv[5]*v[1] + mv[9]*v[2] + mv[13];
		float	ez = mv[2]*v[0] + mv[6]*v[1] + mv[10]*v[2] + mv[14];
		float	w = -ez;
		if (w > 0.5f && pr[0] != 0 && pr[5] != 0)
		{
			float	nx = (pr[0]*ex + pr[8]*ez) / w, ny = (pr[5]*ey + pr[9]*ez) / w;
			nx = floor (nx * gw + 0.5f) / gw;
			ny = floor (ny * gh + 0.5f) / gh;
			ex = (nx * w - pr[8]*ez) / pr[0];
			ey = (ny * w - pr[9]*ez) / pr[5];
		}
		out[i*3+0] = ex;
		out[i*3+1] = ey;
		out[i*3+2] = ez;
	}
	return out;
}

static void ZS_DrawCPU (zskel_t *sk, float (*skin)[12], const vec3_t shadevec, qboolean overbright, float alpha, qboolean opaque)
{
	qboolean	ps1 = Zero_PS1Fixed ();
	float		*xyz;
	byte		*rgba;
	int		i, k, pass, passes;
	int		nj = q_max (1, sk->numjoints);
	qboolean	cheap = z_skel_cheap.value != 0;
	qboolean	combine = overbright && gl_texture_env_combine;
	qboolean	twopass = overbright && !gl_texture_env_combine && opaque;
	zs_vcache_t	*vc = ZS_VCacheSlot (currententity, sk, nj, z_skel_cheap.value == 1);	/* 2 = cheap but never reused (for measuring) */

	xyz = vc->xyz;
	rgba = vc->rgba;
	if (cheap)
	{
		float	light[7];
		size_t	matbytes = (size_t) nj * 12 * sizeof (float);

		if (!vc->xyz_valid || memcmp (vc->mats, skin, matbytes))
		{	/* the pose moved: one bone per vertex, positions only */
			for (i = 0; i < sk->numverts; i++)
			{
				const zskelvert_t	*v = &sk->verts[i];
				const float		*m;
				int			b = 0;
				if (v->weight[1] > v->weight[b]) b = 1;
				if (v->weight[2] > v->weight[b]) b = 2;
				if (v->weight[3] > v->weight[b]) b = 3;
				m = skin[v->bone[b]];
				xyz[i*3+0] = m[0]*v->xyz[0] + m[1]*v->xyz[1] + m[2]*v->xyz[2] + m[3];
				xyz[i*3+1] = m[4]*v->xyz[0] + m[5]*v->xyz[1] + m[6]*v->xyz[2] + m[7];
				xyz[i*3+2] = m[8]*v->xyz[0] + m[9]*v->xyz[1] + m[10]*v->xyz[2] + m[11];
			}
			memcpy (vc->mats, skin, matbytes);
			vc->xyz_valid = true;
			vc->rgba_valid = false;
			zs_stat_vmiss++;
		}
		else
			zs_stat_vhit++;

		light[0] = lightcolor[0]; light[1] = lightcolor[1]; light[2] = lightcolor[2];
		light[3] = shadevec[0]; light[4] = shadevec[1]; light[5] = shadevec[2];
		light[6] = alpha;
		if (!vc->rgba_valid || memcmp (vc->light, light, sizeof (light)))
		{	/* the shade vector is taken into each bone's space once, so a vertex costs one dot product */
			static float	bl[ZSKEL_MAXBONES][3];
			int		lc[3];
			byte		a = (byte) CLAMP (0, (int)(alpha * 255.0f), 255);

			for (k = 0; k < nj; k++)
			{
				const float	*m = skin[k];
				float		s = sqrt (m[0]*m[0] + m[4]*m[4] + m[8]*m[8]);
				s = s > 0 ? 1.0f / s : 0;
				bl[k][0] = (m[0]*shadevec[0] + m[4]*shadevec[1] + m[8]*shadevec[2]) * s;
				bl[k][1] = (m[1]*shadevec[0] + m[5]*shadevec[1] + m[9]*shadevec[2]) * s;
				bl[k][2] = (m[2]*shadevec[0] + m[6]*shadevec[1] + m[10]*shadevec[2]) * s;
			}
			for (k = 0; k < 3; k++)
				lc[k] = (int) CLAMP (0.0f, lightcolor[k] * 512.0f, 8192.0f);	/* 8.8 fixed, per 127.5 of shade */
			for (i = 0; i < sk->numverts; i++)
			{
				const zskelvert_t	*v = &sk->verts[i];
				const float		*l;
				float			d;
				int			b = 0, di, c;
				if (v->weight[1] > v->weight[b]) b = 1;
				if (v->weight[2] > v->weight[b]) b = 2;
				if (v->weight[3] > v->weight[b]) b = 3;
				l = bl[v->bone[b]];
				d = v->normal[0]*l[0] + v->normal[1]*l[1] + v->normal[2]*l[2];
				d = d < 0 ? 1 + d * (13.0f / 44.0f) : 1 + d;
				di = (int)(d * 127.5f);		/* shade 0..2 as 0..255 */
				if (di < 0) di = 0;
				c = (lc[0] * di) >> 8; rgba[i*4+0] = (byte) (c > 255 ? 255 : c);
				c = (lc[1] * di) >> 8; rgba[i*4+1] = (byte) (c > 255 ? 255 : c);
				c = (lc[2] * di) >> 8; rgba[i*4+2] = (byte) (c > 255 ? 255 : c);
				rgba[i*4+3] = a;
			}
			memcpy (vc->light, light, sizeof (light));
			vc->rgba_valid = true;
		}
	}
	else
	for (i = 0; i < sk->numverts; i++)
	{
		const zskelvert_t	*v = &sk->verts[i];
		float	mb[12], n[3], d, w;
		const float	*m;
		int	b;
		if (v->weight[0] == 255)
			m = skin[v->bone[0]];	/* one bone: no blending needed */
		else
		{
			memset (mb, 0, sizeof (mb));
			for (b = 0; b < 4; b++)
			{
				if (!v->weight[b])
					continue;
				w = v->weight[b] * (1.0f / 255.0f);
				for (k = 0; k < 12; k++)
					mb[k] += skin[v->bone[b]][k] * w;
			}
			m = mb;
		}
		xyz[i*3+0] = m[0]*v->xyz[0] + m[1]*v->xyz[1] + m[2]*v->xyz[2] + m[3];
		xyz[i*3+1] = m[4]*v->xyz[0] + m[5]*v->xyz[1] + m[6]*v->xyz[2] + m[7];
		xyz[i*3+2] = m[8]*v->xyz[0] + m[9]*v->xyz[1] + m[10]*v->xyz[2] + m[11];
		n[0] = m[0]*v->normal[0] + m[1]*v->normal[1] + m[2]*v->normal[2];
		n[1] = m[4]*v->normal[0] + m[5]*v->normal[1] + m[6]*v->normal[2];
		n[2] = m[8]*v->normal[0] + m[9]*v->normal[1] + m[10]*v->normal[2];
		d = sqrt (n[0]*n[0] + n[1]*n[1] + n[2]*n[2]);
		d = d > 0 ? (n[0]*shadevec[0] + n[1]*shadevec[1] + n[2]*shadevec[2]) / d : 0;
		d = d < 0 ? 1 + d * (13.0f / 44.0f) : 1 + d;
		for (k = 0; k < 3; k++)
			rgba[i*4+k] = (byte) CLAMP (0, (int)(lightcolor[k] * d * 255.0f), 255);
		rgba[i*4+3] = (byte) CLAMP (0, (int)(alpha * 255.0f), 255);
	}

	if (zp_active)
	{
		double now = Sys_DoubleTime ();
		zs_t_skin += now - zs_t_mark;
		zs_t_mark = now;
	}
	GL_BindBuffer (GL_ARRAY_BUFFER, 0);
	GL_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, 0);
	glEnableClientState (GL_VERTEX_ARRAY);
	glEnableClientState (GL_COLOR_ARRAY);
	glEnableClientState (GL_TEXTURE_COORD_ARRAY);
	if (ps1)
	{
		xyz = ZS_PS1Snap (xyz, sk->numverts);
		glPushMatrix ();
		glLoadIdentity ();
	}
	glVertexPointer (3, GL_FLOAT, 0, xyz);
	glColorPointer (4, GL_UNSIGNED_BYTE, 0, rgba);
	glTexCoordPointer (2, GL_FLOAT, sizeof (zskelvert_t), sk->verts[0].st);
	if (combine)
	{
		glTexEnvi (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_COMBINE_EXT);
		glTexEnvi (GL_TEXTURE_ENV, GL_COMBINE_RGB_EXT, GL_MODULATE);
		glTexEnvi (GL_TEXTURE_ENV, GL_SOURCE0_RGB_EXT, GL_TEXTURE);
		glTexEnvi (GL_TEXTURE_ENV, GL_SOURCE1_RGB_EXT, GL_PRIMARY_COLOR_EXT);
		glTexEnvf (GL_TEXTURE_ENV, GL_RGB_SCALE_EXT, 2.0f);
	}
	else
		glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
	glEnable (GL_ALPHA_TEST);
	passes = twopass ? 2 : 1;
	for (pass = 0; pass < passes; pass++)
	{
		if (pass == 1)
		{	/* add the same image once more on top of itself: 2x */
			glEnable (GL_BLEND);
			glBlendFunc (GL_ONE, GL_ONE);
			glDepthMask (GL_FALSE);
			glDepthFunc (GL_EQUAL);
			Fog_StartAdditive ();
		}
		for (i = 0; i < sk->nummeshes; i++)
		{
			if (!sk->meshes[i].numtris || (currententity && !ZS_MeshVisible (currententity, sk, i)))
				continue;
			GL_Bind (sk->meshes[i].tex ? sk->meshes[i].tex : notexture);
			glDrawElements (GL_TRIANGLES, sk->meshes[i].numtris * 3, GL_UNSIGNED_INT, sk->indexes + sk->meshes[i].firsttri * 3);
		}
		if (pass == 1)
		{
			Fog_StopAdditive ();
			glDepthFunc (GL_LEQUAL);
			glDepthMask (GL_TRUE);
			glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			glDisable (GL_BLEND);
		}
	}
	glDisable (GL_ALPHA_TEST);
	if (combine)
		glTexEnvf (GL_TEXTURE_ENV, GL_RGB_SCALE_EXT, 1.0f);
	glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
	glDisableClientState (GL_TEXTURE_COORD_ARRAY);
	glDisableClientState (GL_COLOR_ARRAY);
	glDisableClientState (GL_VERTEX_ARRAY);
	if (ps1)
		glPopMatrix ();
	glColor4f (1, 1, 1, 1);
	rs_aliaspolys += sk->numtris;
	if (zp_active)
	{
		zs_t_gl += Sys_DoubleTime () - zs_t_mark;
		zs_t_calls++;
		zs_t_verts += sk->numverts;
		zs_t_tris += sk->numtris;
		zs_t_bones += sk->numjoints;
	}
}


void R_SkelPrepareLighting (entity_t *e, float *shadevec, qboolean *overbright);

/* ---------------------------------------------------------------- ragdolls (client side, cosmetic)

When a skeletal entity starts a sequence whose activity is ACT_DIE*, and its
.zsk has "ragdoll" lines, the death animation is replaced by physics: every
ragdoll part becomes a rigid body (zero_phys) in a client-side world built
from the map's hull 0, starting from the pose of that moment. Bones without a
part ride along with their parent. Like GoldSrc/Source corpses this is
presentation only: the server never sees it, so it costs no bandwidth and
cannot disagree between players in a way that matters.

z_ragdoll 0/1, z_ragdoll_max (simultaneous ragdolls, default 6)
*/

cvar_t	z_ragdoll = {"z_ragdoll", "1", CVAR_ARCHIVE, 0.0f, NULL, NULL, NULL};
cvar_t	z_ragdoll_max = {"z_ragdoll_max", "6", CVAR_ARCHIVE, 0.0f, NULL, NULL, NULL};
cvar_t	z_ragdoll_tone = {"z_ragdoll_tone", "0.07", CVAR_NONE, 0.0f, NULL, NULL, NULL};	/* muscle pull at the hand-off, per substep */
cvar_t	z_ragdoll_relax = {"z_ragdoll_relax", "0.45", CVAR_NONE, 0.0f, NULL, NULL, NULL};	/* seconds for the muscles to let go */
cvar_t	z_ragdoll_dbg = {"z_ragdoll_dbg", "0", CVAR_NONE, 0.0f, NULL, NULL, NULL};

#define ZR_MAXINST	8
#define ZR_BODIES	(ZR_MAXINST * ZSKEL_MAXRAG)
#define ZR_STEP		(1.0f / 60.0f)
#ifndef ZR_HINGE_SWING
#define ZR_HINGE_SWING	8.0f	/* sideways play of a knee / elbow */
#endif
#ifndef ZR_HINGE_SLACK
#define ZR_HINGE_SLACK	5.0f	/* a straight limb must not rest exactly on its limit */
#endif

typedef struct
{
	entity_t	*ent;
	qmodel_t	*model;
	int		seq;
	double		born, seen;
	int		numparts;
	int		body[ZSKEL_MAXRAG];
	float		offset[ZSKEL_MAXRAG][12];	/* bone from body */
	short		partof[ZSKEL_MAXBONES];		/* bone -> part, -1 = follows its parent */
	short		jparent[ZSKEL_MAXRAG];		/* part -> parent part, -1 = root */
	float		invoff[ZSKEL_MAXRAG][12];	/* body from bone */
	double		dstart, down_at;		/* death start; when the pelvis reached the floor (measured) */
	float		floor_z;
	float		(*local)[12];			/* frozen parent-space matrices, numjoints */
	float		(*world0)[12];			/* pose at the moment of death, numjoints */
} zrinst_t;

#define ZR_SET(v,a,b,c) ((v)[0] = (a), (v)[1] = (b), (v)[2] = (c))
static zrinst_t		zr_inst[ZR_MAXINST];
static zphys_world_t	*zr_world;
static void		*zr_mem;
static double		zr_time, zr_acc;
static float		zr_wbuf[ZSKEL_MAXBONES][12];
static float		zr_amodel[ZSKEL_MAXBONES][12], zr_askin[ZSKEL_MAXBONES][12];	/* death animation pose */

static void ZR_MatQuat (const float m[12], float q[4])
{
	float tr = m[0] + m[5] + m[10], s;
	if (tr > 0)
	{
		s = sqrtf (tr + 1.0f) * 2;
		q[3] = 0.25f * s; q[0] = (m[9] - m[6]) / s; q[1] = (m[2] - m[8]) / s; q[2] = (m[4] - m[1]) / s;
	}
	else if (m[0] > m[5] && m[0] > m[10])
	{
		s = sqrtf (1.0f + m[0] - m[5] - m[10]) * 2;
		q[3] = (m[9] - m[6]) / s; q[0] = 0.25f * s; q[1] = (m[1] + m[4]) / s; q[2] = (m[2] + m[8]) / s;
	}
	else if (m[5] > m[10])
	{
		s = sqrtf (1.0f + m[5] - m[0] - m[10]) * 2;
		q[3] = (m[2] - m[8]) / s; q[0] = (m[1] + m[4]) / s; q[1] = 0.25f * s; q[2] = (m[6] + m[9]) / s;
	}
	else
	{
		s = sqrtf (1.0f + m[10] - m[0] - m[5]) * 2;
		q[3] = (m[4] - m[1]) / s; q[0] = (m[2] + m[8]) / s; q[1] = (m[6] + m[9]) / s; q[2] = 0.25f * s;
	}
	s = sqrtf (q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3]);
	q[0] /= s; q[1] /= s; q[2] /= s; q[3] /= s;
}

/* when the death animation hands over: a "ragdoll" event in the sequence, else
   27% of it (at most 0.55 s) -- the hit and the buckling knees stay animated */
static double ZR_HandoffTime (const zskel_t *sk, int seq)
{
	const zskelanim_t *a = &sk->anims[seq];
	int i;
	double def = q_min (0.55, 0.27 * a->num / (a->fps > 0 ? a->fps : 15));
	/* the model's own "ragdoll" event wins when it comes earlier than the tuned default */
	for (i = 0; i < sk->numevents; i++)
		if (sk->events[i].seq == seq && !strcmp (sk->events[i].name, "ragdoll"))
			return q_min (def, sk->events[i].frame / (a->fps > 0 ? a->fps : 15));
	return def;
}

static void ZR_Trace (void *user, const float start[3], const float end[3], zphys_hit_t *out)
{
	trace_t	tr;
	vec3_t	s, e;
	(void) user;
	memset (&tr, 0, sizeof (tr));
	tr.fraction = 1;
	tr.allsolid = true;
	VectorCopy (start, s);
	VectorCopy (end, e);
	VectorCopy (end, tr.endpos);
	if (cl.worldmodel)
		SV_RecursiveHullCheck (&cl.worldmodel->hulls[0], 0, 0, 1, s, e, &tr);
	out->fraction = tr.fraction;
	VectorCopy (tr.endpos, out->endpos);
	VectorCopy (tr.plane.normal, out->normal);
	out->startsolid = tr.startsolid;
	out->allsolid = tr.allsolid;
}

static void ZR_Free (zrinst_t *r)
{
	int i;
	if (zr_world)
		for (i = 0; i < r->numparts; i++)
			if (r->body[i] >= 0)
				zphys_remove_body (zr_world, r->body[i]);
	free (r->local);
	free (r->world0);
	memset (r, 0, sizeof (*r));
}

static void ZR_Clear (void)
{
	int i;
	for (i = 0; i < ZR_MAXINST; i++)
		if (zr_inst[i].ent)
			ZR_Free (&zr_inst[i]);
	if (zr_mem)
	{
		free (zr_mem);
		zr_mem = NULL;
		zr_world = NULL;
	}
	zr_time = zr_acc = 0;
}

static qboolean ZR_World (void)
{
	size_t sz;
	if (zr_world)
		return true;
	sz = zphys_world_size (ZR_BODIES, ZR_BODIES);
	if (!(zr_mem = malloc (sz)))
		return false;
	zr_world = zphys_world_init (zr_mem, sz, ZR_BODIES, ZR_BODIES);
	zphys_set_world (zr_world, ZR_Trace, NULL, NULL);
	zphys_params (zr_world)->sleep_time = 1.0f;
	return true;
}

/* entity transform as the renderer builds it (R_RotateForEntity, unscaled) */
static void ZR_EntityMatrix (const entity_t *e, float m[12])
{
	float	q[4], t[4], one[3] = {1, 1, 1};
	float	yaw = DEG2RAD (e->angles[YAW]) * 0.5f, pitch = DEG2RAD (e->angles[PITCH]) * -0.5f, roll = DEG2RAD (e->angles[ROLL]) * 0.5f;
	float	qz[4] = {0, 0, sinf (yaw), cosf (yaw)}, qy[4] = {0, sinf (pitch), 0, cosf (pitch)}, qx[4] = {sinf (roll), 0, 0, cosf (roll)};
	ZS_QuatMul (qz, qy, t);
	ZS_QuatMul (t, qx, q);
	ZS_Matrix (e->origin, q, one, m);
}

static void ZR_QuatFromX (const float *d, float *q)
{
	float c = d[0], l;
	if (c < -0.9999f) { q[0] = 0; q[1] = 0; q[2] = 1; q[3] = 0; return; }
	q[0] = 0; q[1] = -d[2]; q[2] = d[1]; q[3] = 1 + c;
	l = sqrtf (q[1]*q[1] + q[2]*q[2] + q[3]*q[3]);
	q[1] /= l; q[2] /= l; q[3] /= l;
}

static void ZR_BodyMatrix (int body, float m[12])
{
	float p[3], q[4], one[3] = {1, 1, 1};
	zphys_get_body (zr_world, body, p, q, NULL);
	ZS_Matrix (p, q, one, m);
}

static int ZR_IsHinge (const zskelrag_t *r)
{
	return r->swing <= 10 && r->tmax - r->tmin > 60 && r->tmin >= -5;
}

static zrinst_t *ZR_Create (entity_t *e, zskel_t *sk, float (*model)[12])
{
	zrinst_t	*r = NULL;
	float		E[12], fwd[3];
	int		i, j, p, oldest = -1, live = 0;
	const char	*act = sk->anims[e->z_skel_seq].activity;

	if (!ZR_World ())
		return NULL;
	for (i = 0; i < ZR_MAXINST; i++)
	{
		if (!zr_inst[i].ent) { if (!r) r = &zr_inst[i]; continue; }
		live++;
		if (oldest < 0 || zr_inst[i].born < zr_inst[oldest].born)
			oldest = i;
	}
	if (!r || live >= q_max (1, (int) z_ragdoll_max.value))
	{
		if (oldest < 0)
			return NULL;
		ZR_Free (&zr_inst[oldest]);	/* the oldest corpse goes stiff... and goes */
		r = &zr_inst[oldest];
	}
	memset (r, 0, sizeof (*r));
	r->local = (float (*)[12]) malloc (sizeof (float[12]) * sk->numjoints);
	r->world0 = (float (*)[12]) malloc (sizeof (float[12]) * sk->numjoints);
	if (!r->local || !r->world0)
	{
		ZR_Free (r);
		return NULL;
	}
	r->ent = e;
	r->model = e->model;
	r->seq = e->z_skel_seq;
	r->born = r->seen = cl.time;
	r->dstart = e->z_skel_start;
	r->floor_z = e->origin[2];

	ZR_EntityMatrix (e, E);
	fwd[0] = E[0]; fwd[1] = E[4]; fwd[2] = E[8];
	for (j = 0; j < sk->numjoints; j++)
	{
		ZS_Mul (E, model[j], r->world0[j]);
		r->partof[j] = -1;
	}
	for (j = 0; j < sk->numjoints; j++)
	{
		int par = sk->joints[j].parent;
		float inv[12];
		if (par >= 0 && ZS_Invert (r->world0[par], inv))
			ZS_Mul (inv, r->world0[j], r->local[j]);
		else
			memcpy (r->local[j], r->world0[j], sizeof (r->local[j]));
	}

	for (p = 0; p < sk->numrag; p++)
	{
		const zskelrag_t *rg = &sk->rag[p];
		int		b = rg->bone, c, best = -1, par;
		float		head[3], d[3], center[3], q[4], size[3], B0[12], inv[12], bd = -2;

		head[0] = r->world0[b][3]; head[1] = r->world0[b][7]; head[2] = r->world0[b][11];
		/* direction: towards the child that best continues the bone, else away from the parent */
		for (c = 0; c < sk->numjoints; c++)
			if (sk->joints[c].parent == b)
			{
				float v[3], l, dd;
				v[0] = r->world0[c][3] - head[0]; v[1] = r->world0[c][7] - head[1]; v[2] = r->world0[c][11] - head[2];
				l = VectorLength (v);
				if (l < 0.5f) continue;
				VectorScale (v, 1 / l, v);
				/* prefer the bone's own axis (local +Y from the exporter), break ties by length */
				dd = v[0] * r->world0[b][1] + v[1] * r->world0[b][5] + v[2] * r->world0[b][9] + l * 0.001f;
				if (strstr (sk->joints[c].name, "thumb") || strstr (sk->joints[c].name, "weapon"))
					dd -= 1.5f;
				if (dd > bd) { bd = dd; best = c; }
			}
		if (best >= 0)
		{
			d[0] = r->world0[best][3] - head[0]; d[1] = r->world0[best][7] - head[1]; d[2] = r->world0[best][11] - head[2];
		}
		else if ((par = sk->joints[b].parent) >= 0)
		{
			d[0] = head[0] - r->world0[par][3]; d[1] = head[1] - r->world0[par][7]; d[2] = head[2] - r->world0[par][11];
		}
		else
			ZR_SET (d, 0, 0, 1);
		if (VectorNormalize (d) < 1e-4f)
			ZR_SET (d, 0, 0, 1);

		ZR_QuatFromX (d, q);
		if (rg->shape == 0)
		{
			VectorMA (head, rg->radius, d, center);
			ZR_SET (size, rg->radius, 0, 0);
		}
		else if (rg->shape == 2)
		{
			VectorMA (head, rg->length * 0.5f, d, center);
			ZR_SET (size, q_max (0.5f, rg->length * 0.5f), rg->radius, rg->radius);
		}
		else
		{
			VectorMA (head, rg->radius + rg->length * 0.5f, d, center);
			ZR_SET (size, rg->radius, rg->length * 0.5f, 0);
		}
		if (((int) z_ragdoll_dbg.value & 2) && rg->shape == 2)
		{
			VectorMA (head, rg->radius + rg->length * 0.5f, d, center);
			ZR_SET (size, rg->radius, rg->length * 0.5f, 0);
		}
		r->body[p] = zphys_add_body (zr_world, (((int) z_ragdoll_dbg.value & 2) && rg->shape == 2) ? ZPHYS_CAPSULE : rg->shape == 0 ? ZPHYS_SPHERE : rg->shape == 2 ? ZPHYS_BOX : ZPHYS_CAPSULE,
			size, rg->mass, center, q);
		r->numparts = p + 1;
		if (r->body[p] < 0)
		{
			ZR_Free (r);
			return NULL;
		}
		{
			float one[3] = {1, 1, 1};
			ZS_Matrix (center, q, one, B0);
		}
		ZS_Invert (B0, inv);
		ZS_Mul (inv, r->world0[b], r->offset[p]);
		ZS_Invert (r->offset[p], r->invoff[p]);
		r->partof[b] = p;
		r->jparent[p] = -1;

		/* joint to the nearest ancestor that is a part */
		for (par = sk->joints[b].parent; par >= 0 && r->partof[par] < 0; par = sk->joints[par].parent)
			;
		if (par >= 0)
		{
			r->jparent[p] = r->partof[par];
			if (ZR_IsHinge (rg) && !((int) z_ragdoll_dbg.value & 1))
			{
				/* elbows and knees: one bending axis, perpendicular to the limb and to the
				   way it folds (knees fold backwards, elbows forwards) */
				float bend[3], n[3], k;
				qboolean knee = strstr (sk->joints[b].name, "calf") || strstr (sk->joints[b].name, "shin")
					|| strstr (sk->joints[b].name, "knee") || strstr (sk->joints[b].name, "leg");
				VectorScale (fwd, knee ? -1.0f : 1.0f, bend);
				k = DotProduct (bend, d);
				VectorMA (bend, -k, d, bend);
				if (VectorNormalize (bend) < 1e-3f)
					ZR_SET (bend, 0, 0, 1);
				CrossProduct (d, bend, n);
				VectorNormalize (n);
				zphys_add_joint (zr_world, r->body[r->partof[par]], r->body[p], head, n, ZR_HINGE_SWING, rg->tmin - ZR_HINGE_SLACK, rg->tmax);
			}
			else
				zphys_add_joint (zr_world, r->body[r->partof[par]], r->body[p], head, d,
					ZR_IsHinge (rg) ? (rg->tmax - rg->tmin) * 0.5f : rg->swing > 0 ? rg->swing : 5,
					ZR_IsHinge (rg) ? -5.0f : rg->tmin, ZR_IsHinge (rg) ? 5.0f : rg->tmax);
		}
	}

	/* carry on the motion the animation had: pose a moment earlier -> body velocities */
	{
		const float	dt = 1.0f / 30.0f;
		double		t = cl.time - e->z_skel_start;
		float		ent_v[3];
		ZS_EvalPoseAtTime (e, sk, q_max (0.0, t - dt), 1.0f, zr_amodel, zr_askin);
		VectorSubtract (e->msg_origins[0], e->msg_origins[1], ent_v);
		if (cl.mtime[0] - cl.mtime[1] > 0.001)
			VectorScale (ent_v, 1.0f / (float) (cl.mtime[0] - cl.mtime[1]), ent_v);
		if (VectorLength (ent_v) > 600)
			ZR_SET (ent_v, 0, 0, 0);
		for (p = 0; p < r->numparts; p++)
		{
			int	b = sk->rag[p].bone;
			float	Wp[12], Bp[12], Bn[12], qp[4], qn[4], c[4], dq[4], v[3], w[3];
			ZS_Mul (E, zr_amodel[b], Wp);
			ZS_Mul (Wp, r->invoff[p], Bp);
			ZS_Mul (r->world0[b], r->invoff[p], Bn);
			/* a little more than the animation had: the body is heavier than the keyframes */
			v[0] = (Bn[3] - Bp[3]) / dt * 1.3f + ent_v[0];
			v[1] = (Bn[7] - Bp[7]) / dt * 1.3f + ent_v[1];
			v[2] = (Bn[11] - Bp[11]) / dt * 1.3f + ent_v[2] - 90.0f;
			ZR_MatQuat (Bp, qp);
			ZR_MatQuat (Bn, qn);
			c[0] = -qp[0]; c[1] = -qp[1]; c[2] = -qp[2]; c[3] = qp[3];
			ZS_QuatMul (qn, c, dq);
			if (dq[3] < 0) { dq[0] = -dq[0]; dq[1] = -dq[1]; dq[2] = -dq[2]; }
			w[0] = 2 * dq[0] / dt; w[1] = 2 * dq[1] / dt; w[2] = 2 * dq[2] / dt;
			if (VectorLength (v) > 800) VectorScale (v, 800 / VectorLength (v), v);
			if (VectorLength (w) > 20) VectorScale (w, 20 / VectorLength (w), w);
			zphys_set_velocity (zr_world, r->body[p], v, w);
		}
		(void) act;
		(void) fwd;
	}
	return r;
}

/* muscles: every joint pulls towards the death animation's pose at this moment
   (its last frame once it is over), strongly at the hand-off, then letting go */
static void ZR_Muscles (zrinst_t *r, entity_t *e, zskel_t *sk)
{
	double	t = cl.time - e->z_skel_start, since = cl.time - r->born;
	float	tone = z_ragdoll_tone.value * expf (-(float) since / q_max (0.05f, z_ragdoll_relax.value)) + 0.004f;
	int	p;
	ZS_EvalPoseAtTime (e, sk, t, 1.0f, zr_amodel, zr_askin);
	for (p = 0; p < r->numparts; p++)
	{
		int	pp = r->jparent[p], j;
		float	A[12], B[12], qa[4], qb[4], c[4], rel[4];
		if (pp < 0)
			continue;
		j = zphys_find_joint (zr_world, r->body[pp], r->body[p]);
		if (j < 0)
			continue;
		ZS_Mul (zr_amodel[sk->rag[pp].bone], r->invoff[pp], A);
		ZS_Mul (zr_amodel[sk->rag[p].bone], r->invoff[p], B);
		ZR_MatQuat (A, qa);
		ZR_MatQuat (B, qb);
		c[0] = -qa[0]; c[1] = -qa[1]; c[2] = -qa[2]; c[3] = qa[3];
		ZS_QuatMul (c, qb, rel);
		zphys_joint_drive (zr_world, j, rel, tone, 1.8f);	/* joint friction stays */
	}
}

static void ZR_StepWorld (void)
{
	double dt;
	if (!zr_world)
		return;
	dt = cl.time - zr_time;
	zr_time = cl.time;
	if (dt <= 0 || dt > 0.25)
		return;		/* paused, demo seek, or a long hitch */
	zr_acc += dt;
	while (zr_acc >= ZR_STEP)
	{
		zphys_step (zr_world, ZR_STEP);
		zr_acc -= ZR_STEP;
	}
}

static qboolean ZR_Pose (entity_t *e, zskel_t *sk, float (*model)[12], float (*skin)[12])
{
	zrinst_t	*r = NULL;
	float		E[12], invE[12];
	int		i, j;
	const char	*act;
	static int	stepframe = -1;

	if (!z_ragdoll.value || !sk->numrag || e->z_skel_seq < 0 || e->z_skel_seq >= sk->numanims)
		return false;
	for (i = 0; i < ZR_MAXINST; i++)
		if (zr_inst[i].ent == e && zr_inst[i].model == e->model)
			r = &zr_inst[i];
	act = sk->anims[e->z_skel_seq].activity;
	if (strncmp (act, "ACT_DIE", 7) || (r && r->seq != e->z_skel_seq))
	{
		if (r)
			ZR_Free (r);	/* got up, or a new death: start over */
		if (strncmp (act, "ACT_DIE", 7))
			return false;
		r = NULL;
	}
	if (stepframe != r_framecount)
	{
		stepframe = r_framecount;
		ZR_StepWorld ();
		/* corpses nobody draws any more (entity gone) */
		for (i = 0; i < ZR_MAXINST; i++)
			if (zr_inst[i].ent && cl.time - zr_inst[i].seen > 1.0)
				ZR_Free (&zr_inst[i]);
	}
	if (!r && cl.time - e->z_skel_start < ZR_HandoffTime (sk, e->z_skel_seq))
		return false;		/* the start of the death is still animated */
	if (!r && !(r = ZR_Create (e, sk, model)))
		return false;
	r->seen = cl.time;
	if (!r->down_at && r->numparts)
	{
		float c[3], q[4];
		zphys_get_body (zr_world, r->body[0], c, q, NULL);
		if (c[2] < r->floor_z + 10)
			r->down_at = cl.time - r->dstart;
	}
	ZR_Muscles (r, e, sk);

	ZR_EntityMatrix (e, E);
	if (!ZS_Invert (E, invE))
		return false;
	for (j = 0; j < sk->numjoints; j++)
	{
		int p = r->partof[j], par = sk->joints[j].parent;
		if (p >= 0)
		{
			float B[12];
			ZR_BodyMatrix (r->body[p], B);
			ZS_Mul (B, r->offset[p], zr_wbuf[j]);
		}
		else if (par >= 0)
			ZS_Mul (zr_wbuf[par], r->local[j], zr_wbuf[j]);
		else
			memcpy (zr_wbuf[j], r->world0[j], sizeof (zr_wbuf[j]));
		ZS_Mul (invE, zr_wbuf[j], model[j]);
		ZS_Mul (model[j], sk->invbind[j], skin[j]);
	}
	return true;
}

static void ZR_Info_f (void)
{
	int i, n = 0, parts = 0;
	for (i = 0; i < ZR_MAXINST; i++)
		if (zr_inst[i].ent)
			n++, parts += zr_inst[i].numparts;
	Con_Printf ("ragdolls: %d (%d bodies), %d awake, %d world traces last step\n", n, parts,
		zr_world ? zphys_num_awake (zr_world) : 0, zr_world ? zphys_num_traces (zr_world) : 0);
	for (i = 0; i < ZR_MAXINST; i++)
		if (zr_inst[i].ent)
			Con_Printf ("  ragdoll %d: hand-off %.2f s after death, pelvis on the floor at %.2f s\n", i,
				zr_inst[i].born - zr_inst[i].dstart, zr_inst[i].down_at);
	for (i = 0; i < ZR_MAXINST && Cmd_Argc () > 1; i++)
		if (zr_inst[i].ent)
		{
			int p;
			for (p = 0; p < zr_inst[i].numparts; p++)
			{
				float v[3], w[3], x[3], q[4];
				int sl;
				zphys_get_body (zr_world, zr_inst[i].body[p], x, q, &sl);
				zphys_get_velocity (zr_world, zr_inst[i].body[p], v, w);
				Con_Printf ("  part %d at %.1f %.1f %.1f  v %.2f  w %.2f%s\n", p, x[0], x[1], x[2], VectorLength (v), VectorLength (w), sl ? " sleeping" : "");
			}
		}
}

/* bodygroups: body value = skin >> 4 (skin & 15 stays the texture), HL-style
   mixed radix over the model's groups; meshes of unchosen options are hidden */
static qboolean ZS_MeshVisible (const entity_t *e, const zskel_t *sk, int mesh)
{
	int g, body, base = 1;
	if (!sk->zm || !sk->zm->num_bodygroups)
		return true;
	body = e->skinnum >> 4;
	for (g = 0; g < sk->zm->num_bodygroups; g++)
	{
		const zskel_bodygroup_t *bg = &sk->zm->bodygroups[g];
		int k, choice = bg->count > 0 ? (body / base) % bg->count : 0;
		for (k = 0; k < bg->count; k++)
			if (bg->meshes[k] == mesh)
				return k == choice;
		base *= q_max (1, bg->count);
	}
	return true;
}

void R_DrawSkelModel (entity_t *e)
{
	zskel_t		*sk = (zskel_t *) e->model->skel;
	vec3_t		shadevec;
	qboolean	overbright;
	float		alpha;
	int		i, mode, njoints;
	qboolean	cpu;
	double		t_start = zp_active ? Sys_DoubleTime () : 0;

	if (!sk || R_CullModelForEntity (e))
		return;
	zs_stat_drawn++;
	/* GPU skinning when possible; CPU skinning on GL without GLSL, for models with
	   more bones than the driver's uniform budget, or when z_skel_gpu is 0 */
	cpu = !zs_program || !z_skel_gpu.value || sk->numjoints > zs_maxgpubones;
	if (!sk->textures_loaded)
	{
		ZS_LoadTextures (e->model, sk);
		sk->textures_loaded = true;
	}
	if (!cpu && !sk->vbo)
		ZS_Upload (sk);

	njoints = q_max (1, sk->numjoints);
	if (sk->numjoints)
	{
		ZS_DrawEntityPose (e, sk, zs_modelbuf, zs_bonebuf);
		ZR_Pose (e, sk, zs_modelbuf, zs_bonebuf);	/* death -> ragdoll, when the model has one */
	}
	else
	{
		memset (zs_bonebuf[0], 0, sizeof (zs_bonebuf[0]));
		zs_bonebuf[0][0] = zs_bonebuf[0][5] = zs_bonebuf[0][10] = 1;
		memcpy (zs_modelbuf[0], zs_bonebuf[0], sizeof (zs_modelbuf[0]));
	}

	currententity = e;
	R_SkelPrepareLighting (e, shadevec, &overbright);
	alpha = ENTALPHA_DECODE (e->alpha);
	mode = R_GetRenderMode (e);

	glPushMatrix ();
	R_RotateForEntity (e->origin, e->angles, e->scale);

	if (mode != kRenderNormal)
		R_SetRenderMode (mode);
	else if (alpha < 1)
	{
		glDepthMask (GL_FALSE);
		glEnable (GL_BLEND);
	}

	if (cpu)
	{
		if (zp_active)
		{	/* everything up to here: pose, lighting, GL state */
			zs_t_mark = Sys_DoubleTime ();
			zs_t_pose += zs_t_mark - t_start;
		}
		ZS_DrawCPU (sk, zs_bonebuf, shadevec, overbright, alpha, mode == kRenderNormal && alpha >= 1);
	}
	else
	{
	GL_UseProgramFunc (zs_program);
	qglUniform4fv (zs_bonesLoc, njoints * 3, &zs_bonebuf[0][0]);
	GL_Uniform3fFunc (zs_shadevecLoc, shadevec[0], shadevec[1], shadevec[2]);
	GL_Uniform4fFunc (zs_lightLoc, lightcolor[0], lightcolor[1], lightcolor[2], alpha);
	GL_Uniform1iFunc (zs_texLoc, 0);
	GL_Uniform1iFunc (zs_overbrightLoc, overbright);
	Zero_SetPS1Uniform (zs_ps1Loc);

	GL_BindBuffer (GL_ARRAY_BUFFER, sk->vbo);
	GL_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, sk->ibo);
	for (i = 0; i < 5; i++)
		GL_EnableVertexAttribArrayFunc (i);
	GL_VertexAttribPointerFunc (0, 3, GL_FLOAT, GL_FALSE, sizeof (zskelvert_t), (void *) offsetof (zskelvert_t, xyz));
	GL_VertexAttribPointerFunc (1, 3, GL_FLOAT, GL_FALSE, sizeof (zskelvert_t), (void *) offsetof (zskelvert_t, normal));
	GL_VertexAttribPointerFunc (2, 2, GL_FLOAT, GL_FALSE, sizeof (zskelvert_t), (void *) offsetof (zskelvert_t, st));
	GL_VertexAttribPointerFunc (3, 4, GL_UNSIGNED_BYTE, GL_FALSE, sizeof (zskelvert_t), (void *) offsetof (zskelvert_t, bone));
	GL_VertexAttribPointerFunc (4, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof (zskelvert_t), (void *) offsetof (zskelvert_t, weight));

	GL_SelectTexture (GL_TEXTURE0);
	for (i = 0; i < sk->nummeshes; i++)
	{
		if (!sk->meshes[i].numtris || !ZS_MeshVisible (e, sk, i))
			continue;
		GL_Bind (sk->meshes[i].tex ? sk->meshes[i].tex : notexture);
		glDrawElements (GL_TRIANGLES, sk->meshes[i].numtris * 3, GL_UNSIGNED_INT,
				(void *)(intptr_t)(sk->meshes[i].firsttri * 3 * sizeof (unsigned int)));
	}
	rs_aliaspolys += sk->numtris;

	for (i = 0; i < 5; i++)
		GL_DisableVertexAttribArrayFunc (i);
	GL_UseProgramFunc (0);
	GL_BindBuffer (GL_ARRAY_BUFFER, 0);
	GL_BindBuffer (GL_ELEMENT_ARRAY_BUFFER, 0);
	}

	if (mode != kRenderNormal)
		R_SetRenderMode (kRenderNormal);
	else if (alpha < 1)
	{
		glDepthMask (GL_TRUE);
		glDisable (GL_BLEND);
	}
	glPopMatrix ();

	if (z_skel_debug.value && sk->numjoints > 0)
		ZS_DrawDebug (e, sk, zs_modelbuf);
}

/* ---------------------------------------------------------------- preview & crowd benchmark commands */

#define ZSKEL_MAXBENCH	512
#define ZSB_MAXFRAMES	1024
#define ZSB_PASSES	3
#define ZSB_ROUNDS	4

static entity_t		zs_test_ent;
static qboolean		zs_test_on;
static entity_t		zs_bench_ents[ZSKEL_MAXBENCH];
static int		zs_bench_count;
static const qmodel_t	*zs_bench_worldmodel;
static int		zs_bench_mapserial;	/* host_mapserial at the time the bench entities were placed */

/* the model entries are about to be wiped and reused (Zero_ContentLatch): the test and
   bench entities point into them, so they go; z_skeltest / z_skelbench place them again */
void Zero_SkelDropTestEnts (void)
{
	zs_test_on = false;
	memset (&zs_test_ent, 0, sizeof (zs_test_ent));
	zs_bench_count = 0;
	memset (zs_bench_ents, 0, sizeof (zs_bench_ents));
}

static void ZS_Seq_f (void)
{
	if (Cmd_Argc () < 2 || !zs_test_on)
	{
		Con_Printf ("z_skelseq <sequence>: change what the z_skeltest model plays, without moving it\n");
		return;
	}
	zs_test_ent.frame = atoi (Cmd_Argv (1));
}

static void ZS_Test_f (void)
{
	vec3_t		fwd, right, up;
	qmodel_t	*m;

	if (Cmd_Argc () < 2)
	{
		Con_Printf ("z_skeltest <model.iqm> [sequence]   |   z_skeltest off\n");
		return;
	}
	if (!strcmp (Cmd_Argv (1), "off") || cls.state != ca_connected)
	{
		zs_test_on = false;
		return;
	}
	m = Mod_ForNameClient (Cmd_Argv (1), false);	/* drawn only: the content rung's variant */
	if (!m)
	{
		Con_Printf ("z_skeltest: can't load %s\n", Cmd_Argv (1));
		return;
	}
	memset (&zs_test_ent, 0, sizeof (zs_test_ent));
	zs_test_ent.model = m;
	zs_test_ent.frame = (Cmd_Argc () > 2) ? atoi (Cmd_Argv (2)) : 0;
	zs_test_ent.alpha = ENTALPHA_DEFAULT;
	zs_test_ent.scale = ENTSCALE_DEFAULT;
	AngleVectors (cl.viewangles, fwd, right, up);
	fwd[2] = 0;
	VectorNormalize (fwd);
	VectorMA (r_refdef.vieworg, 96, fwd, zs_test_ent.origin);
	zs_test_ent.origin[2] -= 22;	/* roughly floor level for a standing player */
	if (cl.worldmodel)
	{
		/* stand it on the floor below that point (models have their origin at the feet) */
		trace_t	tr;
		vec3_t	down;
		memset (&tr, 0, sizeof (tr));
		tr.fraction = 1;
		tr.allsolid = true;
		VectorCopy (zs_test_ent.origin, down);
		down[2] -= 512;
		VectorCopy (down, tr.endpos);
		SV_RecursiveHullCheck (&cl.worldmodel->hulls[0], 0, 0, 1, zs_test_ent.origin, down, &tr);
		if (!tr.startsolid && tr.fraction < 1 && m->type == mod_skel)
			VectorCopy (tr.endpos, zs_test_ent.origin);
	}
	zs_test_ent.angles[1] = cl.viewangles[1] + 180;
	zs_test_on = true;
	if (m->type == mod_skel)
	{
		zskel_t *sk = (zskel_t *) m->skel;
		int i;
		Con_Printf ("%s: %d verts, %d tris, %d joints, %d sequences, %d events, %d attachments, %d hitboxes\n",
			    m->name, sk->numverts, sk->numtris, sk->numjoints, sk->numanims,
			    sk->numevents, sk->numattachments, sk->numhitboxes);
		for (i = 0; i < sk->numanims; i++)
			Con_Printf ("  %d %s (%d frames, %.0f fps%s%s%s)\n",
				    i, sk->anims[i].name, sk->anims[i].num, sk->anims[i].fps,
				    sk->anims[i].loop ? ", loop" : "",
				    sk->anims[i].activity[0] ? ", " : "",
				    sk->anims[i].activity);
	}
}

/* called from CL_RelinkEntities after the normal entities are linked */
void Zero_SkelAddTestEntity (void)
{
	int i;

	if (cl.worldmodel != zs_bench_worldmodel || host_mapserial != zs_bench_mapserial)
	{
		zs_bench_count = 0;
		zs_bench_worldmodel = cl.worldmodel;
		zs_bench_mapserial = host_mapserial;
	}
	if (zs_test_on && zs_test_ent.model && cl_numvisedicts < MAX_VISEDICTS)
		cl_visedicts[cl_numvisedicts++] = &zs_test_ent;
	for (i = 0; i < zs_bench_count && cl_numvisedicts < MAX_VISEDICTS; i++)
		if (zs_bench_ents[i].model)
			cl_visedicts[cl_numvisedicts++] = &zs_bench_ents[i];
}

static int ZS_CompareDouble (const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return (x > y) - (x < y);
}

/* Places the N crowd entities on a 48-unit grid in front of the camera at yaw_deg,
   spanning near (< 600), mid (600..1400), and far (1500+ units) LOD bands */
static void ZS_PositionBenchCrowd (int n, float yaw_deg)
{
	vec3_t	angles, fwd, right, up;
	int	i, cols = 6, total_rows, r0, r1;

	angles[0] = 0.0f;
	angles[1] = yaw_deg;
	angles[2] = 0.0f;
	AngleVectors (angles, fwd, right, up);
	total_rows = (n + cols - 1) / cols;
	r0 = q_max (1, total_rows / 3);
	r1 = q_max (r0 + 1, (total_rows * 2) / 3);

	for (i = 0; i < n; i++)
	{
		entity_t	*e = &zs_bench_ents[i];
		int		col = i % cols;
		int		row = i / cols;
		float		right_dist = ((float) col - (cols - 1) * 0.5f) * 48.0f;
		float		fwd_dist;

		if (row < r0)
			fwd_dist = 240.0f + (float) row * 48.0f;		/* near (< 600): 240, 288, 336... */
		else if (row < r1)
			fwd_dist = 672.0f + (float)(row - r0) * 48.0f;		/* mid (600..1400): 672, 720, 768... */
		else
			fwd_dist = 1536.0f + (float)(row - r1) * 48.0f;		/* far (1500+): 1536, 1584, 1632... */

		VectorMA (r_refdef.vieworg, fwd_dist, fwd, e->origin);
		VectorMA (e->origin, right_dist, right, e->origin);
		e->origin[2] = r_refdef.vieworg[2] - 22.0f;
		e->angles[0] = 0.0f;
		e->angles[1] = yaw_deg + 180.0f;
		e->angles[2] = 0.0f;
	}
}

static void ZS_ResetBenchCrowdAnim (int n, qmodel_t *m, const zskel_t *sk, double base_time)
{
	int	i, numanims = q_max (1, sk->numanims);

	for (i = 0; i < n; i++)
	{
		entity_t	*e = &zs_bench_ents[i];
		int		seq = i % numanims;
		/* Distinct sequence (i % numanims) and 0.17s phase steps; modulo 8 so
		   neighbors differ while a realistic subset of a 100+ crowd shares poses */
		double		phase_offset = (double)(i % 8) * 0.17;

		e->model = m;
		e->frame = seq;
		e->alpha = ENTALPHA_DEFAULT;
		e->scale = ENTSCALE_DEFAULT;
		e->z_skel_model = m;
		e->z_skel_seq = seq;
		e->z_skel_prevseq = -1;
		e->z_skel_start = base_time - phase_offset;
		e->z_skel_evtime = phase_offset;
		memset (e->z_skel_ctrl, 0, sizeof (e->z_skel_ctrl));
	}
}

typedef struct
{
	const char	*name;
	int		animlod;
	int		share;
	double		avg_fps, low1_fps, worst_ms, pose_ms;
	int		nframes;
	double		total_sec;
	double		pose_sec;
	long		drawnsum;
	long		evalsum;
	long		skipsum;
	long		sharesum;
	double		times[ZSB_MAXFRAMES];
} zsbpass_t;

static zsbpass_t	zsb_pass[ZSB_PASSES];
static int		zsb_base_numvis;

static void ZS_RunBenchChunk (zsbpass_t *pass, int n_ents, qmodel_t *m, const zskel_t *sk,
			      int count, int round, double base_time, float base_yaw)
{
	int	i;
	double	t0, dt;

	Cvar_SetValueQuick (&z_skel_animlod, (float) pass->animlod);
	Cvar_SetValueQuick (&z_skel_share, (float) pass->share);
	Zero_SkelClearCache ();
	cl.time = base_time + (double)(round * count) * (1.0 / 60.0);
	ZS_ResetBenchCrowdAnim (n_ents, m, sk, cl.time);

	/* Warm-up frame: populate GL state & initial LOD cache before timing */
	r_refdef.viewangles[0] = 0.0f;
	r_refdef.viewangles[1] = base_yaw + (float)(round / (double) ZSB_ROUNDS * 360.0);
	r_refdef.viewangles[2] = 0.0f;
	ZS_PositionBenchCrowd (n_ents, r_refdef.viewangles[1]);
	cl_numvisedicts = zsb_base_numvis;
	Zero_SkelAddTestEntity ();
	zs_bench_timing = false;
	GL_BeginRendering (&glx, &gly, &glwidth, &glheight);
	R_RenderView ();
	GL_EndRendering ();
	glFinish ();

	for (i = 0; i < count; i++)
	{
		cl.time = base_time + (double)(round * count + i + 1) * (1.0 / 60.0);
		r_refdef.viewangles[0] = 0.0f;
		r_refdef.viewangles[1] = base_yaw + (float)((i + round / (double) ZSB_ROUNDS) / count * 360.0);
		r_refdef.viewangles[2] = 0.0f;
		ZS_PositionBenchCrowd (n_ents, r_refdef.viewangles[1]);

		cl_numvisedicts = zsb_base_numvis;
		Zero_SkelAddTestEntity ();

		zs_stat_pose_sec = 0.0;
		zs_stat_drawn = 0;
		zs_stat_eval = 0;
		zs_stat_skipped = 0;
		zs_stat_shared = 0;
		zs_bench_timing = true;

		t0 = Sys_DoubleTime ();
		GL_BeginRendering (&glx, &gly, &glwidth, &glheight);
		R_RenderView ();
		glFinish ();
		dt = Sys_DoubleTime () - t0;

		zs_bench_timing = false;
		pass->times[pass->nframes++] = dt;
		pass->total_sec += dt;
		pass->pose_sec += zs_stat_pose_sec;
		pass->drawnsum += zs_stat_drawn;
		pass->evalsum += zs_stat_eval;
		pass->skipsum += zs_stat_skipped;
		pass->sharesum += zs_stat_shared;
	}
	GL_EndRendering ();
}

static void ZS_Bench_f (void)
{
	static const char	*names[ZSB_PASSES] = {
		"1. off (0/0)",
		"2. anim LOD (1/0)",
		"3. LOD+share (1/1)"
	};
	static const int	lods[ZSB_PASSES] = { 0, 1, 1 };
	static const int	shares[ZSB_PASSES] = { 0, 0, 1 };
	const char		*model_name = "models/robot.iqm";
	qmodel_t		*m = NULL;
	zskel_t			*sk;
	int			n_ents = 120, frames = 240, chunk, i, r, k, clean_vis;
	float			old_animlod, old_share, old_fogcull;
	double			old_cltime;
	vec3_t			old_angles;
	qboolean		old_test_on;
	zsbpass_t		*p;

	if (Cmd_Argc () >= 2 && !strcmp (Cmd_Argv (1), "off"))
	{
		zs_bench_count = 0;
		zs_mute_events = false;
		Zero_SkelClearCache ();
		Con_Printf ("z_skelbench: crowd cleared\n");
		return;
	}
	if (cls.state != ca_connected || !cl.worldmodel)
	{
		Con_Printf ("z_skelbench: load a map first\n");
		return;
	}

	if (zs_test_on && zs_test_ent.model && zs_test_ent.model->type == mod_skel)
		model_name = zs_test_ent.model->name;

	if (Cmd_Argc () > 1)
		n_ents = atoi (Cmd_Argv (1));
	if (Cmd_Argc () > 2)
	{
		const char *arg2 = Cmd_Argv (2);
		if (arg2[0] >= '0' && arg2[0] <= '9' && !strchr (arg2, '.') && !strchr (arg2, '/'))
			frames = atoi (arg2);
		else
		{
			model_name = arg2;
			if (Cmd_Argc () > 3)
				frames = atoi (Cmd_Argv (3));
		}
	}

	n_ents = CLAMP (1, n_ents, ZSKEL_MAXBENCH);
	frames = CLAMP (ZSB_ROUNDS * 8, frames, ZSB_MAXFRAMES);
	chunk = frames / ZSB_ROUNDS;
	frames = chunk * ZSB_ROUNDS;

	m = Mod_ForName (model_name, false);
	if (!m || m->type != mod_skel || !(sk = (zskel_t *) m->skel))
	{
		Con_Printf ("z_skelbench: can't load skeletal model %s\n", model_name);
		return;
	}

	/* Strip any previously linked preview/bench entities from cl_visedicts before saving base count */
	clean_vis = 0;
	for (i = 0; i < cl_numvisedicts; i++)
	{
		entity_t *ve = cl_visedicts[i];
		if (ve == &zs_test_ent)
			continue;
		if (ve >= &zs_bench_ents[0] && ve < &zs_bench_ents[ZSKEL_MAXBENCH])
			continue;
		cl_visedicts[clean_vis++] = ve;
	}
	cl_numvisedicts = clean_vis;
	zsb_base_numvis = clean_vis;

	memset (zs_bench_ents, 0, sizeof (zs_bench_ents));
	zs_bench_count = n_ents;
	zs_bench_worldmodel = cl.worldmodel;
	zs_bench_mapserial = host_mapserial;

	old_animlod = z_skel_animlod.value;
	old_share = z_skel_share.value;
	old_fogcull = z_fogcull.value;
	old_cltime = cl.time;
	old_test_on = zs_test_on;
	VectorCopy (r_refdef.viewangles, old_angles);

	zs_test_on = false;
	zs_mute_events = true;
	Cvar_SetValueQuick (&z_fogcull, 0.0f);	/* keep 1500+ unit LOD tier visible during benchmark */

	memset (zsb_pass, 0, sizeof (zsb_pass));
	for (i = 0; i < ZSB_PASSES; i++)
	{
		zsb_pass[i].name = names[i];
		zsb_pass[i].animlod = lods[i];
		zsb_pass[i].share = shares[i];
	}

	for (r = 0; r < ZSB_ROUNDS; r++)
		for (k = 0; k < ZSB_PASSES; k++)
			ZS_RunBenchChunk (&zsb_pass[(k + r) % ZSB_PASSES], n_ents, m, sk,
					  chunk, r, old_cltime, old_angles[1]);

	for (i = 0; i < ZSB_PASSES; i++)
	{
		p = &zsb_pass[i];
		qsort (p->times, p->nframes, sizeof (double), ZS_CompareDouble);
		p->avg_fps = (p->total_sec > 0.0) ? (p->nframes / p->total_sec) : 0.0;
		p->low1_fps = (p->times[(int)(p->nframes * 0.99)] > 0.0) ? (1.0 / p->times[(int)(p->nframes * 0.99)]) : 0.0;
		p->worst_ms = p->times[p->nframes - 1] * 1000.0;
		p->pose_ms = (p->pose_sec * 1000.0) / p->nframes;
	}

	Con_Printf ("\nZero skelbench: %d entities (%s, %d bones, %d tris), %d frames x %d passes (%d rounds)\n",
		    n_ents, m->name, sk->numjoints, sk->numtris, frames, ZSB_PASSES, ZSB_ROUNDS);
	Con_Printf ("pass                 avg fps   1%%low  worst ms  pose ms/f   drawn  eval/f  skip(LOD)/f  shared/f\n");
	for (i = 0; i < ZSB_PASSES; i++)
	{
		p = &zsb_pass[i];
		Con_Printf ("%-19s %8.1f %7.1f %9.2f %10.4f %7.1f %7.1f %12.1f %9.1f\n",
			    p->name, p->avg_fps, p->low1_fps, p->worst_ms, p->pose_ms,
			    (double) p->drawnsum / p->nframes,
			    (double) p->evalsum / p->nframes,
			    (double) p->skipsum / p->nframes,
			    (double) p->sharesum / p->nframes);
	}
	Con_Printf ("totals (%d frames): pass 3 evaluated %ld poses, skipped %ld (LOD), shared %ld (vs %ld in pass 1)\n",
		    frames, zsb_pass[2].evalsum, zsb_pass[2].skipsum, zsb_pass[2].sharesum, zsb_pass[0].evalsum);

	/* Restore scene state and leave the crowd in front of the player until 'z_skelbench off' */
	cl.time = old_cltime;
	VectorCopy (old_angles, r_refdef.viewangles);
	zs_test_on = old_test_on;
	Cvar_SetValueQuick (&z_skel_animlod, old_animlod);
	Cvar_SetValueQuick (&z_skel_share, old_share);
	Cvar_SetValueQuick (&z_fogcull, old_fogcull);
	Zero_SkelClearCache ();
	ZS_ResetBenchCrowdAnim (n_ents, m, sk, cl.time);
	ZS_PositionBenchCrowd (n_ents, old_angles[1]);
	cl_numvisedicts = zsb_base_numvis;
	Zero_SkelAddTestEntity ();
}


/* z_skelcheck: poses the preview entity through both evaluators over a few seconds
   and prints the largest skinning-matrix difference (two independent implementations) */
static void ZS_Check_f (void)
{
	static float	m1[ZSKEL_MAXBONES][12], s1[ZSKEL_MAXBONES][12], m2[ZSKEL_MAXBONES][12], s2[ZSKEL_MAXBONES][12];
	entity_t	tmp;
	zskel_t		*sk;
	float		lib = z_skel_lib.value, worst = 0;
	int		seq, step, j, k, n = 0;

	if (!zs_test_on || !zs_test_ent.model || zs_test_ent.model->type != mod_skel || !(sk = (zskel_t *) zs_test_ent.model->skel))
	{
		Con_Printf ("z_skelcheck: show a model with z_skeltest first\n");
		return;
	}
	if (!sk->zm)
	{
		Con_Printf ("z_skelcheck: zero_skel did not load this model\n");
		return;
	}
	for (seq = 0; seq < sk->numanims; seq++)
		for (step = 0; step < 20; step++)
		{
			tmp = zs_test_ent;
			tmp.frame = seq;
			tmp.z_skel_model = tmp.model;
			tmp.z_skel_seq = seq;
			tmp.z_skel_prevseq = -1;
			tmp.z_skel_start = cl.time - step * 0.137;
			tmp.z_skel_evtime = 1e9;	/* no event spam */
			z_skel_lib.value = 0;
			ZS_EntityPose (&tmp, sk, m1, s1, false);
			z_skel_lib.value = 1;
			ZS_EntityPose (&tmp, sk, m2, s2, false);
			for (j = 0; j < sk->numjoints; j++)
				for (k = 0; k < 12; k++)
					worst = q_max (worst, fabs (s1[j][k] - s2[j][k]));
			n++;
		}
	z_skel_lib.value = lib;
	Con_Printf ("z_skelcheck: %d poses x %d bones, largest skin matrix difference %g\n", n, sk->numjoints, worst);
}

static void ZS_CpuInfo_f (void)
{
	Con_Printf ("z_skelcpu: cheap %d, animfps %g, skinned %d, reused %d\n", (int) z_skel_cheap.value,
		z_skel_animfps.value, zs_stat_vmiss, zs_stat_vhit);
	if (zs_t_calls)
		Con_Printf ("z_skelcpu: %d draws, per draw: %d verts %d tris %d bones, pose %.1f us, skin %.1f us, gl %.1f us\n",
			zs_t_calls, zs_t_verts / zs_t_calls, zs_t_tris / zs_t_calls, zs_t_bones / zs_t_calls,
			zs_t_pose * 1e6 / zs_t_calls, zs_t_skin * 1e6 / zs_t_calls, zs_t_gl * 1e6 / zs_t_calls);
	zs_stat_vmiss = zs_stat_vhit = 0;
	zs_t_pose = zs_t_skin = zs_t_gl = 0;
	zs_t_calls = zs_t_verts = zs_t_tris = zs_t_bones = 0;
}

void Zero_SkelInit (void)
{
	Cvar_RegisterVariable (&z_skel_fade);
	Cvar_RegisterVariable (&z_skel_gpu);
	Cvar_RegisterVariable (&z_skel_lib);
	Cvar_RegisterVariable (&z_skel_debug);	Cvar_RegisterVariable (&z_skel_animlod);
	Cvar_RegisterVariable (&z_skel_animlod_dist);
	Cvar_RegisterVariable (&z_skel_share);
	Cvar_RegisterVariable (&z_skel_cheap);
	Cvar_RegisterVariable (&z_skel_animfps);
	Cmd_AddCommand ("z_skelcpu", ZS_CpuInfo_f);
	Cmd_AddCommand ("z_skelcheck", ZS_Check_f);
	Cmd_AddCommand ("z_skeltest", ZS_Test_f);
	Cmd_AddCommand ("z_skelseq", ZS_Seq_f);
	Cvar_RegisterVariable (&z_ragdoll);
	Cvar_RegisterVariable (&z_ragdoll_max);
	Cvar_RegisterVariable (&z_ragdoll_dbg);
	Cvar_RegisterVariable (&z_ragdoll_tone);
	Cvar_RegisterVariable (&z_ragdoll_relax);
	Cmd_AddCommand ("z_ragdollinfo", ZR_Info_f);
	Cmd_AddCommand ("z_skelbench", ZS_Bench_f);
}
