/*
Zero Engine -- skeletal models (GPL v2 or later)

Loads IQM v2 models (Inter-Quake Model, a public domain format by Lee Salzman,
written here from the published layout; no Half-Life SDK code is used) and
draws them with GPU skinning. This is the engine half of ZSKEL (see
team/ZSKEL_SPEC.md); the stand-alone animation library (zero_skel.c) written by
the team is meant to replace the small pose evaluator below once it has been
cross-checked against it.

  - model type mod_skel, file "*.iqm", optional "*.zsk" side file (later)
  - entity .frame selects the sequence (QuakeC compatible); a sequence change
    cross-fades from the old pose over z_skel_fade seconds, GoldSrc style
  - GLSL 1.10 vertex skinning, up to ZSKEL_MAXGPUBONES bones, 4 weights/vertex
  - Turok fog, PS1 mode, render modes and Zero lighting behave as on .mdl
  - z_skeltest <model> [sequence]: shows a model 96 units in front of you
*/

#include "quakedef.h"
#include "zero.h"

#define ZSKEL_MAXBONES		256
#define ZSKEL_MAXGPUBONES	64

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
	int	first, num;
	float	fps;
	qboolean loop;
} zskelanim_t;

typedef struct
{
	char		material[64];
	int		firsttri, numtris;
	gltexture_t	*tex;
} zskelmesh_t;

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
	GLuint		vbo, ibo;
} zskel_t;

extern vec3_t	lightcolor;

cvar_t	z_skel_fade = {"z_skel_fade", "0.1", CVAR_ARCHIVE};
cvar_t	z_skel_gpu = {"z_skel_gpu", "1", CVAR_ARCHIVE};

/* ---------------------------------------------------------------- math */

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

#define ZS_IN(ofs, size)	((unsigned long long)(ofs) + (unsigned long long)(size) <= len)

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

	/* triangles: IQM is counter-clockwise, Quake's GL setup culls with clockwise front faces */
	sk->indexes = (unsigned int *) Hunk_AllocName (num_tris * 3 * sizeof (unsigned int), loadname);
	for (i = 0; i < num_tris; i++)
	{
		const unsigned *t = (const unsigned *)(buf + ofs_tris + i * 12);
		unsigned a = LittleLong (t[0]), b = LittleLong (t[1]), c = LittleLong (t[2]);
		if (a >= num_verts || b >= num_verts || c >= num_verts)
			Host_Error ("%s: triangle %u references a missing vertex", mod->name, i);
		sk->indexes[i*3] = a;
		sk->indexes[i*3+1] = c;
		sk->indexes[i*3+2] = b;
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

/* skinning matrices for the entity's current animation state, with a cross-fade
   from the previous sequence (state kept in the entity, render side only) */
static void ZS_EntityPose (entity_t *e, zskel_t *sk, float (*skin)[12])
{
	static float	cur[ZSKEL_MAXBONES * 10], prev[ZSKEL_MAXBONES * 10];
	float		model[ZSKEL_MAXBONES][12], local[12];
	double		t;
	float		fade;
	int		j;

	if (e->z_skel_model != e->model)
	{
		e->z_skel_model = e->model;
		e->z_skel_seq = e->frame;
		e->z_skel_prevseq = -1;
		e->z_skel_start = cl.time;
	}
	else if (e->frame != e->z_skel_seq)
	{
		e->z_skel_prevseq = e->z_skel_seq;
		e->z_skel_prevtime = cl.time - e->z_skel_start;	/* freeze the old sequence where it was */
		e->z_skel_seq = e->frame;
		e->z_skel_start = cl.time;
	}
	t = cl.time - e->z_skel_start;
	ZS_EvalAnim (sk, e->z_skel_seq, t, cur);
	fade = z_skel_fade.value > 0 ? (float)(t / z_skel_fade.value) : 1;
	if (e->z_skel_prevseq >= 0 && fade < 1)
	{
		ZS_EvalAnim (sk, e->z_skel_prevseq, e->z_skel_prevtime, prev);
		for (j = 0; j < sk->numjoints; j++)
			ZS_LerpTRS (prev + j*10, cur + j*10, fade, cur + j*10);
	}
	for (j = 0; j < sk->numjoints; j++)
	{
		ZS_Matrix (cur + j*10, cur + j*10 + 3, cur + j*10 + 7, local);
		if (sk->joints[j].parent >= 0)
			ZS_Mul (model[sk->joints[j].parent], local, model[j]);
		else
			memcpy (model[j], local, sizeof (local));
		ZS_Mul (model[j], sk->invbind[j], skin[j]);
	}
}

void R_SkelPrepareLighting (entity_t *e, float *shadevec, qboolean *overbright);

void R_DrawSkelModel (entity_t *e)
{
	zskel_t		*sk = (zskel_t *) e->model->skel;
	vec3_t		shadevec;
	qboolean	overbright;
	float		alpha;
	int		i, mode, njoints;

	if (!sk || R_CullModelForEntity (e))
		return;
	if (!zs_program || !z_skel_gpu.value)
		return;		/* TODO: CPU skinning path for GL without GLSL */
	if (sk->numjoints > zs_maxgpubones)
	{
		Con_DPrintf ("%s: %d bones, GPU limit %d\n", e->model->name, sk->numjoints, zs_maxgpubones);
		return;
	}
	if (!sk->vbo)
	{
		ZS_Upload (sk);
		ZS_LoadTextures (e->model, sk);
	}

	njoints = q_max (1, sk->numjoints);
	if (sk->numjoints)
		ZS_EntityPose (e, sk, zs_bonebuf);
	else
	{
		memset (zs_bonebuf[0], 0, sizeof (zs_bonebuf[0]));
		zs_bonebuf[0][0] = zs_bonebuf[0][5] = zs_bonebuf[0][10] = 1;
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
		if (!sk->meshes[i].numtris)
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

	if (mode != kRenderNormal)
		R_SetRenderMode (kRenderNormal);
	else if (alpha < 1)
	{
		glDepthMask (GL_TRUE);
		glDisable (GL_BLEND);
	}
	glPopMatrix ();
}

/* ---------------------------------------------------------------- preview command */

static entity_t	zs_test_ent;
static qboolean	zs_test_on;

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
	m = Mod_ForName (Cmd_Argv (1), false);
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
	zs_test_ent.angles[1] = cl.viewangles[1] + 180;
	zs_test_on = true;
	if (m->type == mod_skel)
	{
		zskel_t *sk = (zskel_t *) m->skel;
		int i;
		Con_Printf ("%s: %d verts, %d tris, %d joints, %d sequences\n", m->name, sk->numverts, sk->numtris, sk->numjoints, sk->numanims);
		for (i = 0; i < sk->numanims; i++)
			Con_Printf ("  %d %s (%d frames, %.0f fps%s)\n", i, sk->anims[i].name, sk->anims[i].num, sk->anims[i].fps, sk->anims[i].loop ? ", loop" : "");
	}
}

/* called from CL_RelinkEntities after the normal entities are linked */
void Zero_SkelAddTestEntity (void)
{
	if (zs_test_on && zs_test_ent.model && cl_numvisedicts < MAX_VISEDICTS)
		cl_visedicts[cl_numvisedicts++] = &zs_test_ent;
}

void Zero_SkelInit (void)
{
	Cvar_RegisterVariable (&z_skel_fade);
	Cvar_RegisterVariable (&z_skel_gpu);
	Cmd_AddCommand ("z_skeltest", ZS_Test_f);
}
