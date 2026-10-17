/*
Zero Engine -- zero_phys: small deterministic rigid-body core (GPL v2 or later)
See zero_phys.h. Independent implementation; no third-party physics code.

Per zphys_step(dt):
  1. world contacts: every awake body probes the world from its centre (6 axis
     rays + a swept ray), keeping up to ZP_MAXPLANES planes -- 7 traces per body
  2. broad phase: body pairs whose bounding spheres (plus margin) overlap
  3. N substeps: integrate, project contacts / joints / limits on positions
     (XPBD with zero compliance), derive velocities, damping
  4. sleeping per island (bodies linked by joints sleep and wake together)
*/

#include <math.h>
#include <string.h>
#include "zero_phys.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define ZP_MAXPLANES	6
#ifndef ZP_ITERS
#define ZP_ITERS 1	/* more contact passes per substep: measured worse (friction sees only the last pass) */
#endif
#ifndef ZP_REV
#define ZP_REV 1
#endif
#define ZP_MAXNEIGH	4
#define ZP_PAIRS_PER_BODY 16
#define ZP_CONTACTS_PER_BODY 32

typedef struct
{
	float	n[3], d;	/* n.p = d is the surface */
} zp_plane_t;

typedef struct
{
	int		active, shape, sleeping;
	float		size[3], bound;		/* bound = bounding sphere radius */
	float		invmass, invI[3];	/* local principal inverse inertia */
	float		x[3], q[4], v[3], w[3];
	float		px[3], pq[4];		/* start of the substep */
	float		v0[3], w0[3];		/* velocities at the start of the substep */
	float		quiet;
	int		island;
	int		numplanes;
	zp_plane_t	planes[ZP_MAXPLANES];
	int		neigh[ZP_MAXNEIGH], numneigh;	/* joined bodies: no collision */
} zp_body_t;

typedef struct
{
	int	a, b;			/* b = -1: the static world */
	float	la[3], lb[3];		/* contact points in body space */
	float	n[3], depth;
} zp_contact_t;

typedef struct
{
	int	a, b;
	float	la[3], lb[3];		/* anchors in body space */
	float	aa[3], ab[3];		/* twist axis in body space */
	float	ba[3], bb[3];		/* reference perpendicular in body space */
	float	swing, tmin, tmax;	/* radians; swing < 0 = free; tmin > tmax = free */
	float	target[4];		/* drive: wanted conj(qa) * qb */
	float	drive, damping;
} zp_joint_t;

struct zphys_world_s
{
	int		max_bodies, max_joints, max_pairs;
	int		numbodies, numjoints, numpairs;
	zp_body_t	*bodies;
	zp_joint_t	*joints;
	int		(*pairs)[2];
	zp_contact_t	*contacts;
	int		numcontacts, max_contacts;
	zphys_trace_fn	trace;
	void		*user;
	float		gravity[3];
	zphys_params_t	params;
	int		traces;
	int		rev;		/* odd substeps walk contact lists backwards: no order bias */
	float		rest_speed;	/* normal speed below which a contact counts as resting */
};

/* ------------------------------------------------------------ vector / quaternion */

static void v_set (float *o, float x, float y, float z) { o[0] = x; o[1] = y; o[2] = z; }
static void v_copy (const float *a, float *o) { o[0] = a[0]; o[1] = a[1]; o[2] = a[2]; }
static void v_add (const float *a, const float *b, float *o) { o[0] = a[0] + b[0]; o[1] = a[1] + b[1]; o[2] = a[2] + b[2]; }
static void v_sub (const float *a, const float *b, float *o) { o[0] = a[0] - b[0]; o[1] = a[1] - b[1]; o[2] = a[2] - b[2]; }
static void v_scale (const float *a, float s, float *o) { o[0] = a[0] * s; o[1] = a[1] * s; o[2] = a[2] * s; }
static void v_ma (const float *a, float s, const float *b, float *o) { o[0] = a[0] + s * b[0]; o[1] = a[1] + s * b[1]; o[2] = a[2] + s * b[2]; }
static float v_dot (const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static float v_len (const float *a) { return sqrtf (v_dot (a, a)); }
static void v_cross (const float *a, const float *b, float *o)
{
	float t[3];
	t[0] = a[1] * b[2] - a[2] * b[1];
	t[1] = a[2] * b[0] - a[0] * b[2];
	t[2] = a[0] * b[1] - a[1] * b[0];
	v_copy (t, o);
}
static float v_norm (float *a)
{
	float l = v_len (a);
	if (l > 1e-9f)
		v_scale (a, 1.0f / l, a);
	return l;
}

static void q_norm (float *q)
{
	float l = sqrtf (q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
	if (l < 1e-9f) { q[0] = q[1] = q[2] = 0; q[3] = 1; return; }
	q[0] /= l; q[1] /= l; q[2] /= l; q[3] /= l;
}

/* o = a * b (x y z w) */
static void q_mul (const float *a, const float *b, float *o)
{
	float t[4];
	t[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
	t[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
	t[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
	t[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
	memcpy (o, t, sizeof (t));
}

static void q_rotate (const float *q, const float *v, float *o)
{
	float t[3], u[3];
	/* v + 2w(q x v) + 2 q x (q x v) */
	v_cross (q, v, t);
	v_scale (t, 2.0f, t);
	v_cross (q, t, u);
	o[0] = v[0] + q[3] * t[0] + u[0];
	o[1] = v[1] + q[3] * t[1] + u[1];
	o[2] = v[2] + q[3] * t[2] + u[2];
}

static void q_unrotate (const float *q, const float *v, float *o)
{
	float c[4];
	c[0] = -q[0]; c[1] = -q[1]; c[2] = -q[2]; c[3] = q[3];
	q_rotate (c, v, o);
}

/* q += 0.5 * (omega, 0) * q, for a small rotation vector omega (radians) */
static void q_add_rot (float *q, const float *omega)
{
	float r[4], t[4];
	r[0] = omega[0]; r[1] = omega[1]; r[2] = omega[2]; r[3] = 0;
	q_mul (r, q, t);
	q[0] += 0.5f * t[0]; q[1] += 0.5f * t[1]; q[2] += 0.5f * t[2]; q[3] += 0.5f * t[3];
	q_norm (q);
}

/* ------------------------------------------------------------ body helpers */

static float b_invmass (const zp_body_t *b)
{
	return b->sleeping ? 0.0f : b->invmass;
}

/* world inverse inertia applied to a world vector */
static void b_invI_mul (const zp_body_t *b, const float *vw, float *o)
{
	float l[3];
	if (b->sleeping || b->invmass == 0)
	{
		v_set (o, 0, 0, 0);
		return;
	}
	q_unrotate (b->q, vw, l);
	l[0] *= b->invI[0]; l[1] *= b->invI[1]; l[2] *= b->invI[2];
	q_rotate (b->q, l, o);
}

static float b_wpos (const zp_body_t *b, const float *r, const float *n)
{
	float rn[3], t[3];
	if (b->sleeping || b->invmass == 0)
		return 0;
	v_cross (r, n, rn);
	b_invI_mul (b, rn, t);
	return b->invmass + v_dot (rn, t);
}

static float b_wrot (const zp_body_t *b, const float *n)
{
	float t[3];
	if (b->sleeping || b->invmass == 0)
		return 0;
	b_invI_mul (b, n, t);
	return v_dot (n, t);
}

static void b_point (const zp_body_t *b, const float *local, float *o)
{
	q_rotate (b->q, local, o);
	v_add (o, b->x, o);
}

/* positional correction: A moves along -n, B along +n, removing c along n at the
   given arms (B may be NULL = static world). Returns the impulse magnitude. */
static float apply_pos (zp_body_t *a, zp_body_t *b, const float *ra, const float *rb, const float *n, float c)
{
	float wa = b_wpos (a, ra, n), wb = b ? b_wpos (b, rb, n) : 0, lam, p[3], t[3], u[3];
	if (wa + wb < 1e-12f)
		return 0;
	lam = c / (wa + wb);
	v_scale (n, lam, p);
	if (wa > 0)
	{
		v_ma (a->x, -b_invmass (a), p, a->x);
		v_cross (ra, p, t);
		b_invI_mul (a, t, u);
		v_scale (u, -1, u);
		q_add_rot (a->q, u);
	}
	if (b && wb > 0)
	{
		v_ma (b->x, b_invmass (b), p, b->x);
		v_cross (rb, p, t);
		b_invI_mul (b, t, u);
		q_add_rot (b->q, u);
	}
	return lam;
}

/* angular correction: A rotates +theta about n, B -theta, split by inertia */
static void apply_rot (zp_body_t *a, zp_body_t *b, const float *n, float theta)
{
	float wa = b_wrot (a, n), wb = b_wrot (b, n), p, t[3], u[3];
	if (wa + wb < 1e-12f)
		return;
	p = theta / (wa + wb);
	v_scale (n, p, t);
	if (wa > 0)
	{
		b_invI_mul (a, t, u);
		q_add_rot (a->q, u);
	}
	if (wb > 0)
	{
		b_invI_mul (b, t, u);
		v_scale (u, -1, u);
		q_add_rot (b->q, u);
	}
}

/* collision points of a shape in body space: core points + radius */
static int b_proxies (const zp_body_t *b, float pts[9][3], float *radius)
{
	int i;
	switch (b->shape)
	{
	case ZPHYS_SPHERE:
		v_set (pts[0], 0, 0, 0);
		*radius = b->size[0];
		return 1;
	case ZPHYS_CAPSULE:
		v_set (pts[0], -b->size[1], 0, 0);
		v_set (pts[1], b->size[1], 0, 0);
		v_set (pts[2], 0, 0, 0);
		*radius = b->size[0];
		return 3;
	default:
		{
			/* rounded corners: the points sit a little inside, with that much radius,
			   so a corner resting on an aligned box lies over its face, not on its edge */
			float m = b->size[0] < b->size[1] ? b->size[0] : b->size[1], in;
			m = m < b->size[2] ? m : b->size[2];
			in = m * 0.1f;
			in = in < 0.25f ? 0.25f : in > 2.0f ? 2.0f : in;
			for (i = 0; i < 8; i++)
				v_set (pts[i], (i & 1) ? b->size[0] - in : in - b->size[0], (i & 2) ? b->size[1] - in : in - b->size[1], (i & 4) ? b->size[2] - in : in - b->size[2]);
			*radius = in;
		}
		return 8;
	}
}

/* ------------------------------------------------------------ setup */

size_t zphys_world_size (int max_bodies, int max_joints)
{
	if (max_bodies < 1 || max_joints < 0)
		return 0;
	return sizeof (zphys_world_t) + 16
		+ (size_t) max_bodies * sizeof (zp_body_t)
		+ (size_t) max_joints * sizeof (zp_joint_t)
		+ (size_t) max_bodies * ZP_PAIRS_PER_BODY * sizeof (int[2])
		+ (size_t) max_bodies * ZP_CONTACTS_PER_BODY * sizeof (zp_contact_t) + 80;
}

static void *zp_align (void *p)
{
	uintptr_t u = (uintptr_t) p;
	return (void *) ((u + 15) & ~(uintptr_t) 15);
}

zphys_world_t *zphys_world_init (void *mem, size_t size, int max_bodies, int max_joints)
{
	zphys_world_t	*w;
	char		*p;
	if (!mem || size < zphys_world_size (max_bodies, max_joints))
		return NULL;
	memset (mem, 0, size);
	w = (zphys_world_t *) zp_align (mem);
	p = (char *) (w + 1);
	w->bodies = (zp_body_t *) zp_align (p);
	p = (char *) (w->bodies + max_bodies);
	w->joints = (zp_joint_t *) zp_align (p);
	p = (char *) (w->joints + max_joints);
	w->pairs = (int (*)[2]) zp_align (p);
	p = (char *) (w->pairs + max_bodies * ZP_PAIRS_PER_BODY);
	w->contacts = (zp_contact_t *) zp_align (p);
	w->max_contacts = max_bodies * ZP_CONTACTS_PER_BODY;
	w->max_bodies = max_bodies;
	w->max_joints = max_joints;
	w->max_pairs = max_bodies * ZP_PAIRS_PER_BODY;
	v_set (w->gravity, 0, 0, -800);
	w->params.substeps = 8;
	w->params.friction = 0.6f;
	w->params.linear_damping = 0.05f;
	w->params.angular_damping = 0.15f;
	w->params.sleep_speed = 3.0f;
	w->params.sleep_time = 0.6f;
	return w;
}

void zphys_set_world (zphys_world_t *w, zphys_trace_fn fn, void *user, const float gravity[3])
{
	w->trace = fn;
	w->user = user;
	if (gravity)
		v_copy (gravity, w->gravity);
}

zphys_params_t *zphys_params (zphys_world_t *w)
{
	return &w->params;
}

int zphys_add_body (zphys_world_t *w, int shape, const float size[3], float mass, const float pos[3], const float rot[4])
{
	int		i;
	zp_body_t	*b;
	float		r, h, I[3];

	if (!w || !size || !pos || shape < ZPHYS_SPHERE || shape > ZPHYS_BOX)
		return -1;
	for (i = 0; i < w->max_bodies; i++)
		if (!w->bodies[i].active)
			break;
	if (i == w->max_bodies)
		return -1;
	b = &w->bodies[i];
	memset (b, 0, sizeof (*b));
	b->active = 1;
	b->shape = shape;
	v_copy (size, b->size);
	if (shape == ZPHYS_SPHERE)
	{
		r = size[0];
		if (!(r > 0)) return -1;
		b->bound = r;
		I[0] = I[1] = I[2] = 0.4f * mass * r * r;
	}
	else if (shape == ZPHYS_CAPSULE)
	{
		r = size[0]; h = size[1];
		if (!(r > 0) || h < 0) return -1;
		b->bound = r + h;
		I[0] = 0.5f * mass * r * r;
		I[1] = I[2] = mass * (3 * r * r + (2 * h + 2 * r) * (2 * h + 2 * r)) / 12.0f;
	}
	else
	{
		if (!(size[0] > 0 && size[1] > 0 && size[2] > 0)) return -1;
		b->bound = v_len (size);
		I[0] = mass * (4 * size[1] * size[1] + 4 * size[2] * size[2]) / 12.0f;
		I[1] = mass * (4 * size[0] * size[0] + 4 * size[2] * size[2]) / 12.0f;
		I[2] = mass * (4 * size[0] * size[0] + 4 * size[1] * size[1]) / 12.0f;
	}
	if (mass > 0)
	{
		b->invmass = 1.0f / mass;
		b->invI[0] = 1.0f / I[0]; b->invI[1] = 1.0f / I[1]; b->invI[2] = 1.0f / I[2];
	}
	v_copy (pos, b->x);
	if (rot)
	{
		memcpy (b->q, rot, sizeof (b->q));
		q_norm (b->q);
	}
	else
		b->q[3] = 1;
	if (i >= w->numbodies)
		w->numbodies = i + 1;
	return i;
}

static void zp_unlink (zp_body_t *b, int other)
{
	int k;
	for (k = 0; k < b->numneigh; k++)
		if (b->neigh[k] == other)
		{
			b->neigh[k] = b->neigh[--b->numneigh];
			return;
		}
}

void zphys_remove_body (zphys_world_t *w, int body)
{
	int j;
	if (!w || body < 0 || body >= w->numbodies || !w->bodies[body].active)
		return;
	/* drop its joints and wake what it was holding */
	for (j = 0; j < w->numjoints; j++)
	{
		zp_joint_t *jt = &w->joints[j];
		if (jt->a == body || jt->b == body)
		{
			int other = jt->a == body ? jt->b : jt->a;
			zp_unlink (&w->bodies[other], body);
			w->bodies[other].sleeping = 0;
			w->bodies[other].quiet = 0;
			w->joints[j] = w->joints[--w->numjoints];
			j--;
		}
	}
	for (j = 0; j < w->numbodies; j++)
		if (w->bodies[j].active && w->bodies[j].sleeping)
		{
			float d[3];
			v_sub (w->bodies[j].x, w->bodies[body].x, d);
			if (v_len (d) < w->bodies[j].bound + w->bodies[body].bound + 8)
				w->bodies[j].sleeping = 0, w->bodies[j].quiet = 0;
		}
	w->bodies[body].active = 0;
	while (w->numbodies > 0 && !w->bodies[w->numbodies - 1].active)
		w->numbodies--;
}

void zphys_set_velocity (zphys_world_t *w, int body, const float vel[3], const float angvel[3])
{
	zp_body_t *b;
	if (!w || body < 0 || body >= w->numbodies || !(b = &w->bodies[body])->active || b->invmass == 0)
		return;
	if (vel) v_copy (vel, b->v);
	if (angvel) v_copy (angvel, b->w);
	b->sleeping = 0;
	b->quiet = 0;
}

void zphys_wake (zphys_world_t *w, int body)
{
	if (w && body >= 0 && body < w->numbodies && w->bodies[body].active)
	{
		w->bodies[body].sleeping = 0;
		w->bodies[body].quiet = 0;
	}
}

static void any_perp (const float *a, float *o)
{
	float t[3];
	if (fabsf (a[0]) < 0.6f) v_set (t, 1, 0, 0);
	else v_set (t, 0, 1, 0);
	v_cross (a, t, o);
	v_norm (o);
}

int zphys_add_joint (zphys_world_t *w, int a, int b, const float anchor[3], const float axis[3],
	float swing_deg, float tmin_deg, float tmax_deg)
{
	zp_joint_t	*j;
	zp_body_t	*A, *B;
	float		t[3], ax[3], perp[3];

	if (!w || w->numjoints >= w->max_joints || a == b || a < 0 || b < 0 || a >= w->numbodies || b >= w->numbodies)
		return -1;
	A = &w->bodies[a];
	B = &w->bodies[b];
	if (!A->active || !B->active || A->numneigh >= ZP_MAXNEIGH || B->numneigh >= ZP_MAXNEIGH)
		return -1;
	j = &w->joints[w->numjoints];
	memset (j, 0, sizeof (*j));
	j->a = a;
	j->b = b;
	v_sub (anchor, A->x, t); q_unrotate (A->q, t, j->la);
	v_sub (anchor, B->x, t); q_unrotate (B->q, t, j->lb);
	v_copy (axis, ax);
	if (v_norm (ax) < 1e-6f)
		v_set (ax, 1, 0, 0);
	any_perp (ax, perp);
	q_unrotate (A->q, ax, j->aa); q_unrotate (B->q, ax, j->ab);
	q_unrotate (A->q, perp, j->ba); q_unrotate (B->q, perp, j->bb);
	j->swing = swing_deg < 0 ? -1.0f : swing_deg * (float) (M_PI / 180.0);
	j->tmin = tmin_deg * (float) (M_PI / 180.0);
	j->tmax = tmax_deg * (float) (M_PI / 180.0);
	A->neigh[A->numneigh++] = b;
	B->neigh[B->numneigh++] = a;
	return w->numjoints++;
}

void zphys_apply_impulse (zphys_world_t *w, int body, const float impulse[3], const float at[3])
{
	zp_body_t	*b;
	float		r[3], t[3], u[3];
	if (!w || body < 0 || body >= w->numbodies || !(b = &w->bodies[body])->active || b->invmass == 0)
		return;
	b->sleeping = 0;
	b->quiet = 0;
	v_ma (b->v, b->invmass, impulse, b->v);
	if (at)
	{
		v_sub (at, b->x, r);
		v_cross (r, impulse, t);
		b_invI_mul (b, t, u);
		v_add (b->w, u, b->w);
	}
}

/* ------------------------------------------------------------ world contacts */

static void zp_add_plane (zp_body_t *b, const float *n, const float *p)
{
	int k;
	float d = v_dot (n, p);
	for (k = 0; k < b->numplanes; k++)
		if (v_dot (b->planes[k].n, n) > 0.99f)
		{
			/* same direction: keep the one that sticks out further */
			if (d > b->planes[k].d)
				b->planes[k].d = d;
			return;
		}
	if (b->numplanes == ZP_MAXPLANES)
		return;
	v_copy (n, b->planes[b->numplanes].n);
	b->planes[b->numplanes].d = d;
	b->numplanes++;
}

static void zp_gather_world (zphys_world_t *w, zp_body_t *b, float dt)
{
	static const float dirs[6][3] = {{0,0,-1},{0,0,1},{1,0,0},{-1,0,0},{0,1,0},{0,-1,0}};
	float		end[3], len, speed, pred[3];
	zphys_hit_t	hit;
	int		i;

	b->numplanes = 0;
	if (!w->trace)
		return;
	speed = v_len (b->v);
	len = b->bound + 4.0f + speed * dt * 1.5f;
	for (i = 0; i < 6; i++)
	{
		v_ma (b->x, len, dirs[i], end);
		memset (&hit, 0, sizeof (hit));
		hit.fraction = 1;
		w->trace (w->user, b->x, end, &hit);
		w->traces++;
		if (hit.startsolid || hit.allsolid)
			continue;
		if (hit.fraction < 1)
			zp_add_plane (b, hit.normal, hit.endpos);
	}
	/* fast bodies: what lies along the way */
	if (speed * dt > b->bound * 0.5f)
	{
		v_ma (b->x, dt * 1.5f, b->v, pred);
		v_ma (pred, b->bound / (speed > 0 ? speed : 1), b->v, end);
		memset (&hit, 0, sizeof (hit));
		hit.fraction = 1;
		w->trace (w->user, b->x, end, &hit);
		w->traces++;
		if (!hit.startsolid && hit.fraction < 1)
			zp_add_plane (b, hit.normal, hit.endpos);
	}
}

static void zp_record (zphys_world_t *w, int a, int b, const float *la, const float *lb, const float *n, float depth)
{
	zp_contact_t *c;
	if (w->numcontacts == w->max_contacts)
		return;
	c = &w->contacts[w->numcontacts++];
	c->a = a;
	c->b = b;
	v_copy (la, c->la);
	if (lb) v_copy (lb, c->lb); else v_set (c->lb, 0, 0, 0);
	v_copy (n, c->n);
	c->depth = depth;
}

static void zp_solve_world (zphys_world_t *w, zp_body_t *b)
{
	float	pts[9][3], radius, p[3], r[3], lp[3], nn[3], pen;
	int	np, i, j, k;
	if (!b->numplanes)
		return;
	np = b_proxies (b, pts, &radius);
	for (k = 0; k < b->numplanes; k++)
	{
		const zp_plane_t *pl = &b->planes[k];
		for (j = 0; j < np; j++)
		{
			i = w->rev ? np - 1 - j : j;
			b_point (b, pts[i], p);
			pen = v_dot (pl->n, p) - pl->d - radius;
			if (pen >= 0)
				continue;
			/* the touching surface point, fixed on the body */
			v_ma (p, -radius, pl->n, p);
			v_sub (p, b->x, r);
			q_unrotate (b->q, r, lp);
			v_scale (pl->n, -1, nn);	/* apply_pos moves "a" (the body) along -nn = out of the plane */
			apply_pos (b, NULL, r, NULL, nn, -pen);
			zp_record (w, (int) (b - w->bodies), -1, lp, NULL, nn, -pen);	/* normal A -> B */
		}
	}
}

/* static / dynamic friction after all normal pushes of the substep: the slip of
   each contact point since the substep began is undone up to friction * depth
   (a rolling point does not slip, so rolling is kept) */
static void zp_friction (zphys_world_t *w)
{
	int i;
	for (i = 0; i < w->numcontacts; i++)
	{
		zp_contact_t	*c = &w->contacts[w->rev ? w->numcontacts - 1 - i : i];
		zp_body_t	*A = &w->bodies[c->a], *B = c->b >= 0 ? &w->bodies[c->b] : NULL;
		float		pa[3], pa0[3], pb[3], pb0[3], t[3], slip[3], tl, ra[3], rb[3], lim, amt;

		b_point (A, c->la, pa);
		if (A->sleeping || A->invmass == 0) v_copy (pa, pa0);
		else { q_rotate (A->pq, c->la, t); v_add (t, A->px, pa0); }
		v_sub (pa, pa0, slip);
		if (B)
		{
			b_point (B, c->lb, pb);
			if (B->sleeping || B->invmass == 0) v_copy (pb, pb0);
			else { q_rotate (B->pq, c->lb, t); v_add (t, B->px, pb0); }
			v_sub (slip, pb, slip);
			v_add (slip, pb0, slip);	/* slip = motion(A) - motion(B) */
			v_sub (pb, B->x, rb);
		}
		v_ma (slip, -v_dot (slip, c->n), c->n, slip);
		tl = v_len (slip);
		if (tl < 1e-6f)
			continue;
		lim = w->params.friction * c->depth;
		amt = tl < lim ? tl : lim;
		v_scale (slip, 1.0f / tl, slip);
		v_sub (pa, A->x, ra);
		apply_pos (A, B, ra, B ? rb : NULL, slip, amt);	/* A back along -slip, B along +slip */
	}
}

/* ------------------------------------------------------------ body vs body */

static int zp_joined (const zp_body_t *a, int bi)
{
	int k;
	for (k = 0; k < a->numneigh; k++)
		if (a->neigh[k] == bi)
			return 1;
	return 0;
}

static void zp_broadphase (zphys_world_t *w)
{
	int i, j;
	w->numpairs = 0;
	for (i = 0; i < w->numbodies; i++)
	{
		zp_body_t *a = &w->bodies[i];
		if (!a->active)
			continue;
		for (j = i + 1; j < w->numbodies; j++)
		{
			zp_body_t *b = &w->bodies[j];
			float d[3];
			if (!b->active || (b_invmass (a) == 0 && b_invmass (b) == 0) || zp_joined (a, j))
				continue;
			v_sub (a->x, b->x, d);
			if (v_len (d) > a->bound + b->bound + 4.0f)
				continue;
			if (w->numpairs == w->max_pairs)
				return;
			w->pairs[w->numpairs][0] = i;
			w->pairs[w->numpairs][1] = j;
			w->numpairs++;
		}
	}
}

/* closest points between segments p1-q1 and p2-q2 */
static void zp_seg_seg (const float *p1, const float *q1, const float *p2, const float *q2, float *c1, float *c2)
{
	float d1[3], d2[3], r[3], a, e, f, s, t, b, c, den;
	v_sub (q1, p1, d1); v_sub (q2, p2, d2); v_sub (p1, p2, r);
	a = v_dot (d1, d1); e = v_dot (d2, d2); f = v_dot (d2, r);
	if (a < 1e-9f && e < 1e-9f) { v_copy (p1, c1); v_copy (p2, c2); return; }
	if (a < 1e-9f) { s = 0; t = f / e; t = t < 0 ? 0 : t > 1 ? 1 : t; }
	else
	{
		c = v_dot (d1, r);
		if (e < 1e-9f) { t = 0; s = -c / a; s = s < 0 ? 0 : s > 1 ? 1 : s; }
		else
		{
			b = v_dot (d1, d2);
			den = a * e - b * b;
			s = den > 1e-9f ? (b * f - c * e) / den : 0;
			s = s < 0 ? 0 : s > 1 ? 1 : s;
			t = (b * s + f) / e;
			if (t < 0) { t = 0; s = -c / a; s = s < 0 ? 0 : s > 1 ? 1 : s; }
			else if (t > 1) { t = 1; s = (b - c) / a; s = s < 0 ? 0 : s > 1 ? 1 : s; }
		}
	}
	v_ma (p1, s, d1, c1);
	v_ma (p2, t, d2, c2);
}

/* sphere (centre c, radius r) against box body: penetration along n (box -> sphere) */
static int zp_sphere_box (const zp_body_t *box, const float *c, float r, float *n, float *pen, float *onbox)
{
	float l[3], q[3], d[3], dist;
	int i;
	v_sub (c, box->x, d);
	q_unrotate (box->q, d, l);
	for (i = 0; i < 3; i++)
		q[i] = l[i] < -box->size[i] ? -box->size[i] : l[i] > box->size[i] ? box->size[i] : l[i];
	v_sub (l, q, d);
	dist = v_len (d);
	if (dist > 1e-6f)
	{
		if (dist >= r)
			return 0;
		v_scale (d, 1.0f / dist, d);
		*pen = r - dist;
	}
	else
	{
		/* centre inside: leave through the nearest face */
		int best = 0;
		float bestd = 1e30f, s = 1;
		for (i = 0; i < 3; i++)
		{
			float m = box->size[i] - fabsf (l[i]);
			if (m < bestd) { bestd = m; best = i; s = l[i] < 0 ? -1.0f : 1.0f; }
		}
		v_set (d, 0, 0, 0);
		d[best] = s;
		q[best] = s * box->size[best];
		*pen = bestd + r;
	}
	q_rotate (box->q, d, n);
	q_rotate (box->q, q, onbox);
	v_add (onbox, box->x, onbox);
	return 1;
}

static void zp_contact (zphys_world_t *w, zp_body_t *a, zp_body_t *b, const float *pa, const float *pb, const float *n, float pen)
{
	float ra[3], rb[3], la[3], lb[3];
	v_sub (pa, a->x, ra);
	v_sub (pb, b->x, rb);
	q_unrotate (a->q, ra, la);	/* body-space contact points, before the push */
	q_unrotate (b->q, rb, lb);
	apply_pos (a, b, ra, rb, n, pen);
	zp_record (w, (int) (a - w->bodies), (int) (b - w->bodies), la, lb, n, pen);
}

static void zp_wake_on_touch (zp_body_t *a, zp_body_t *b)
{
	if (a->sleeping && !b->sleeping && b->invmass > 0) { a->sleeping = 0; a->quiet = 0; }
	if (b->sleeping && !a->sleeping && a->invmass > 0) { b->sleeping = 0; b->quiet = 0; }
}

static void zp_solve_pair (zphys_world_t *w, zp_body_t *a, zp_body_t *b)
{
	float	pa[9][3], pb[9][3], ra, rb, wa[9][3], wb[9][3], n[3], pen, onbox[3], c1[3], c2[3], d[3], dist, sa[3], sb[3];
	int	na, nb, i, k;

	na = b_proxies (a, pa, &ra);
	nb = b_proxies (b, pb, &rb);
	for (i = 0; i < na; i++) b_point (a, pa[i], wa[i]);
	for (i = 0; i < nb; i++) b_point (b, pb[i], wb[i]);

	if (a->shape != ZPHYS_BOX && b->shape != ZPHYS_BOX)
	{
		/* round cores: segment (or point) against segment (or point) */
		zp_seg_seg (wa[0], a->shape == ZPHYS_CAPSULE ? wa[1] : wa[0], wb[0], b->shape == ZPHYS_CAPSULE ? wb[1] : wb[0], c1, c2);
		v_sub (c2, c1, d);
		dist = v_len (d);
		if (dist >= ra + rb)
			return;
		if (dist > 1e-6f) v_scale (d, 1.0f / dist, n);
		else v_set (n, 0, 0, 1);
		zp_wake_on_touch (a, b);
		v_ma (c1, ra, n, sa);
		v_ma (c2, -rb, n, sb);
		zp_contact (w, a, b, sa, sb, n, ra + rb - dist);
		return;
	}
	/* box involved: points of one against the other box (both ways when both boxes) */
	if (b->shape == ZPHYS_BOX)
		for (k = 0; k < na; k++)
		{
			i = w->rev ? na - 1 - k : k;
			b_point (a, pa[i], wa[i]);
			if (zp_sphere_box (b, wa[i], ra, n, &pen, onbox))
			{
				/* n points box(b) -> point(a); contact normal from a to b is -n */
				float nn[3], s[3];
				zp_wake_on_touch (a, b);
				v_scale (n, -1, nn);
				v_ma (wa[i], -ra, n, s);
				zp_contact (w, a, b, s, onbox, nn, pen);
			}
		}
	if (a->shape == ZPHYS_BOX)
		for (k = 0; k < nb; k++)
		{
			i = w->rev ? nb - 1 - k : k;
			b_point (b, pb[i], wb[i]);
			if (zp_sphere_box (a, wb[i], rb, n, &pen, onbox))
			{
				float s[3];
				zp_wake_on_touch (a, b);
				v_ma (wb[i], -rb, n, s);
				zp_contact (w, a, b, onbox, s, n, pen);
			}
		}
}

/* velocity pass (XPBD): a push-out must not turn into a bounce. Removes the
   separating normal velocity the position projection created, keeping only
   restitution (0 here) of the velocity the contact had before the substep. */
static void zp_point_vel (const zp_body_t *b, const float *v, const float *wv, const float *r, float *o)
{
	float t[3];
	if (b->sleeping || b->invmass == 0) { v_set (o, 0, 0, 0); return; }
	v_cross (wv, r, t);
	v_add (v, t, o);
}

static void zp_contact_velocities (zphys_world_t *w)
{
	int i;
	for (i = 0; i < w->numcontacts; i++)
	{
		zp_contact_t	*c = &w->contacts[i];
		zp_body_t	*A = &w->bodies[c->a], *B = c->b >= 0 ? &w->bodies[c->b] : NULL;
		float		ra[3], rb[3], pa[3], pb[3], va[3], vb[3], va0[3], vb0[3], vn, vn0, dv, wa, wb, p, t[3], u[3], imp[3];

		b_point (A, c->la, pa);
		v_sub (pa, A->x, ra);
		zp_point_vel (A, A->v, A->w, ra, va);
		zp_point_vel (A, A->v0, A->w0, ra, va0);
		v_set (vb, 0, 0, 0); v_set (vb0, 0, 0, 0); v_set (rb, 0, 0, 0);
		if (B)
		{
			b_point (B, c->lb, pb);
			v_sub (pb, B->x, rb);
			zp_point_vel (B, B->v, B->w, rb, vb);
			zp_point_vel (B, B->v0, B->w0, rb, vb0);
		}
		v_sub (vb, va, t); vn = v_dot (t, c->n);	/* > 0: separating */
		v_sub (vb0, va0, t); vn0 = v_dot (t, c->n);
		/* restitution 0: separation made by the projection is taken back; an
		   approach is stopped only when it is resting-slow (gravity over a few
		   substeps), so impacts are left to the position solver */
		if (vn > 0)
			dv = -vn;
		else if (vn > -w->rest_speed)
			dv = -vn;
		else
			continue;
		if (fabsf (dv) < 1e-4f)
			continue;
		wa = b_wpos (A, ra, c->n);
		wb = B ? b_wpos (B, rb, c->n) : 0;
		if (wa + wb < 1e-12f)
			continue;
		p = dv / (wa + wb);	/* change of (vB - vA).n */
		v_scale (c->n, p, imp);
		if (wa > 0)
		{
			v_ma (A->v, -b_invmass (A), imp, A->v);
			v_cross (ra, imp, t); b_invI_mul (A, t, u);
			v_sub (A->w, u, A->w);
		}
		if (B && wb > 0)
		{
			v_ma (B->v, b_invmass (B), imp, B->v);
			v_cross (rb, imp, t); b_invI_mul (B, t, u);
			v_add (B->w, u, B->w);
		}
		(void) vn0;
	}
}

/* ------------------------------------------------------------ joints */

static void zp_solve_joint (zphys_world_t *w, zp_joint_t *j)
{
	zp_body_t	*A = &w->bodies[j->a], *B = &w->bodies[j->b];
	float		pa[3], pb[3], d[3], c, ra[3], rb[3], a1[3], a2[3], n[3], ang, b1[3], b2[3], x[3], phi;

	if (A->sleeping && B->sleeping)
		return;
	/* anchor */
	q_rotate (A->q, j->la, ra); v_add (ra, A->x, pa);
	q_rotate (B->q, j->lb, rb); v_add (rb, B->x, pb);
	v_sub (pb, pa, d);
	c = v_norm (d);
	if (c > 1e-5f)
	{
		v_scale (d, -1, n);
		apply_pos (A, B, ra, rb, n, c);
	}
	/* swing cone */
	q_rotate (A->q, j->aa, a1);
	q_rotate (B->q, j->ab, a2);
	if (j->swing >= 0)
	{
		float dt = v_dot (a1, a2);
		dt = dt > 1 ? 1 : dt < -1 ? -1 : dt;
		ang = acosf (dt);
		if (ang > j->swing)
		{
			v_cross (a1, a2, n);
			if (v_norm (n) > 1e-6f)
				apply_rot (A, B, n, ang - j->swing);
			q_rotate (A->q, j->aa, a1);
			q_rotate (B->q, j->ab, a2);
		}
	}
	/* twist about the mean axis */
	if (j->tmin <= j->tmax)
	{
		v_add (a1, a2, n);
		if (v_norm (n) > 1e-6f)
		{
			q_rotate (A->q, j->ba, b1);
			q_rotate (B->q, j->bb, b2);
			v_ma (b1, -v_dot (b1, n), n, b1);
			v_ma (b2, -v_dot (b2, n), n, b2);
			if (v_norm (b1) > 1e-6f && v_norm (b2) > 1e-6f)
			{
				v_cross (b1, b2, x);
				phi = atan2f (v_dot (x, n), v_dot (b1, b2));
				if (phi < j->tmin)
					apply_rot (A, B, n, phi - j->tmin);
				else if (phi > j->tmax)
					apply_rot (A, B, n, phi - j->tmax);
			}
		}
	}
	/* muscle: rotate B towards qa * target (A takes its share of the reaction) */
	if (j->drive > 0)
	{
		float want[4], c[4], dq[4], s2, th;
		q_mul (A->q, j->target, want);
		c[0] = -B->q[0]; c[1] = -B->q[1]; c[2] = -B->q[2]; c[3] = B->q[3];
		q_mul (want, c, dq);
		if (dq[3] < 0) { dq[0] = -dq[0]; dq[1] = -dq[1]; dq[2] = -dq[2]; dq[3] = -dq[3]; }
		s2 = sqrtf (dq[0]*dq[0] + dq[1]*dq[1] + dq[2]*dq[2]);
		if (s2 > 1e-5f)
		{
			th = 2.0f * atan2f (s2, dq[3]);
			v_scale (dq, 1.0f / s2, n);
			apply_rot (A, B, n, -th * j->drive);
		}
	}
}

/* joint friction: relative spin decays (velocity level, after the substep) */
static void zp_joint_damping (zphys_world_t *w, zp_joint_t *j, float h)
{
	zp_body_t	*A = &w->bodies[j->a], *B = &w->bodies[j->b];
	float		rel[3], n[3], len, wa, wb, k, p, t[3], u[3];
	if (j->damping <= 0 || (A->sleeping && B->sleeping))
		return;
	v_sub (B->w, A->w, rel);
	len = v_len (rel);
	if (len < 1e-5f)
		return;
	v_scale (rel, 1.0f / len, n);
	wa = b_wrot (A, n);
	wb = b_wrot (B, n);
	if (wa + wb < 1e-12f)
		return;
	k = 1.0f - expf (-j->damping * h);
	p = len * k / (wa + wb);
	v_scale (n, p, t);
	if (wa > 0) { b_invI_mul (A, t, u); v_add (A->w, u, A->w); }
	if (wb > 0) { b_invI_mul (B, t, u); v_sub (B->w, u, B->w); }
}

int zphys_find_joint (const zphys_world_t *w, int a, int b)
{
	int i;
	for (i = 0; w && i < w->numjoints; i++)
		if (w->joints[i].a == a && w->joints[i].b == b)
			return i;
	return -1;
}

void zphys_joint_drive (zphys_world_t *w, int joint, const float rel_quat[4], float strength, float damping)
{
	zp_joint_t *j;
	if (!w || joint < 0 || joint >= w->numjoints)
		return;
	j = &w->joints[joint];
	if (rel_quat)
	{
		memcpy (j->target, rel_quat, sizeof (j->target));
		q_norm (j->target);
	}
	j->drive = strength < 0 ? 0 : strength > 1 ? 1 : strength;
	j->damping = damping < 0 ? 0 : damping;
}

/* ------------------------------------------------------------ step */

static void zp_islands (zphys_world_t *w)
{
	int i, j, changed = 1;
	for (i = 0; i < w->numbodies; i++)
		w->bodies[i].island = i;
	/* label propagation over joints: smallest index wins (deterministic) */
	while (changed)
	{
		changed = 0;
		for (j = 0; j < w->numjoints; j++)
		{
			zp_body_t *a = &w->bodies[w->joints[j].a], *b = &w->bodies[w->joints[j].b];
			int m = a->island < b->island ? a->island : b->island;
			if (a->island != m) { a->island = m; changed = 1; }
			if (b->island != m) { b->island = m; changed = 1; }
		}
	}
}

void zphys_step (zphys_world_t *w, float dt)
{
	int		s, i, n = w->params.substeps < 1 ? 1 : w->params.substeps;
	float		h = dt / n, ld, ad;
	zp_body_t	*b;

	if (!w || !(dt > 0))
		return;
	w->traces = 0;
	for (i = 0; i < w->numbodies; i++)
	{
		b = &w->bodies[i];
		if (b->active && !b->sleeping && b->invmass > 0)
			zp_gather_world (w, b, dt);
	}
	zp_broadphase (w);

	w->rest_speed = 4.0f * v_len (w->gravity) * h;
	ld = expf (-w->params.linear_damping * h);
	ad = expf (-w->params.angular_damping * h);
	for (s = 0; s < n; s++)
	{
		w->rev = ZP_REV ? (s & 1) : 0;
		for (i = 0; i < w->numbodies; i++)
		{
			b = &w->bodies[i];
			if (!b->active || b->sleeping || b->invmass == 0)
				continue;
			v_copy (b->x, b->px);
			memcpy (b->pq, b->q, sizeof (b->q));
			v_copy (b->v, b->v0);
			v_copy (b->w, b->w0);
			v_ma (b->v, h, w->gravity, b->v);
			v_ma (b->x, h, b->v, b->x);
			{
				float om[3];
				v_scale (b->w, h, om);
				q_add_rot (b->q, om);
			}
		}
		{
			int it;
			/* ZP_ITERS contact passes per substep (1: substeps do the converging) */
			for (it = 0; it < (w->numpairs ? ZP_ITERS : 1); it++)
			{
				w->numcontacts = 0;
				for (i = 0; i < w->numbodies; i++)
				{
					b = &w->bodies[i];
					if (b->active && !b->sleeping && b->invmass > 0)
						zp_solve_world (w, b);
				}
				for (i = 0; i < w->numpairs; i++)
				{
					zp_body_t *a = &w->bodies[w->pairs[i][0]], *c = &w->bodies[w->pairs[i][1]];
					if (b_invmass (a) == 0 && b_invmass (c) == 0)
						continue;
					zp_solve_pair (w, a, c);
				}
			}
		}
		zp_friction (w);
		for (i = 0; i < w->numjoints; i++)
			zp_solve_joint (w, &w->joints[i]);
		/* velocities from what the positions did */
		for (i = 0; i < w->numbodies; i++)
		{
			float dq[4], c[4];
			b = &w->bodies[i];
			if (!b->active || b->sleeping || b->invmass == 0)
				continue;
			v_sub (b->x, b->px, b->v);
			v_scale (b->v, 1.0f / h, b->v);
			c[0] = -b->pq[0]; c[1] = -b->pq[1]; c[2] = -b->pq[2]; c[3] = b->pq[3];
			q_mul (b->q, c, dq);
			v_scale (dq, 2.0f / h, b->w);
			if (dq[3] < 0)
				v_scale (b->w, -1, b->w);
			v_scale (b->v, ld, b->v);
			v_scale (b->w, ad, b->w);
		}
		zp_contact_velocities (w);
		for (i = 0; i < w->numjoints; i++)
			zp_joint_damping (w, &w->joints[i], h);
	}

	/* sleeping, per island */
	zp_islands (w);
	for (i = 0; i < w->numbodies; i++)
	{
		b = &w->bodies[i];
		if (!b->active || b->invmass == 0 || b->sleeping)
			continue;
		if (v_len (b->v) < w->params.sleep_speed && v_len (b->w) * b->bound < w->params.sleep_speed)
			b->quiet += dt;
		else
			b->quiet = 0;
	}
	for (i = 0; i < w->numbodies; i++)
	{
		int k, all = 1, any_awake = 0;
		b = &w->bodies[i];
		if (!b->active || b->invmass == 0 || b->island != i)
			continue;	/* handle each island once, from its smallest member */
		for (k = i; k < w->numbodies; k++)
		{
			zp_body_t *m = &w->bodies[k];
			if (!m->active || m->invmass == 0 || m->island != i)
				continue;
			if (!m->sleeping)
			{
				any_awake = 1;
				if (m->quiet < w->params.sleep_time)
					all = 0;
			}
		}
		if (!any_awake)
			continue;
		for (k = i; k < w->numbodies; k++)
		{
			zp_body_t *m = &w->bodies[k];
			if (!m->active || m->invmass == 0 || m->island != i)
				continue;
			if (all)
			{
				m->sleeping = 1;
				v_set (m->v, 0, 0, 0);
				v_set (m->w, 0, 0, 0);
			}
			else if (m->sleeping)
			{
				m->sleeping = 0;	/* one member moves: the island wakes */
				m->quiet = 0;
			}
		}
	}
}

/* ------------------------------------------------------------ queries */

void zphys_get_body (const zphys_world_t *w, int body, float pos[3], float rot[4], int *sleeping)
{
	const zp_body_t *b;
	if (!w || body < 0 || body >= w->numbodies || !(b = &w->bodies[body])->active)
		return;
	if (pos) v_copy (b->x, pos);
	if (rot) memcpy (rot, b->q, sizeof (b->q));
	if (sleeping) *sleeping = b->sleeping;
}

void zphys_get_velocity (const zphys_world_t *w, int body, float vel[3], float angvel[3])
{
	const zp_body_t *b;
	if (!w || body < 0 || body >= w->numbodies || !(b = &w->bodies[body])->active)
		return;
	if (vel) v_copy (b->v, vel);
	if (angvel) v_copy (b->w, angvel);
}

int zphys_num_awake (const zphys_world_t *w)
{
	int i, n = 0;
	for (i = 0; i < w->numbodies; i++)
		if (w->bodies[i].active && w->bodies[i].invmass > 0 && !w->bodies[i].sleeping)
			n++;
	return n;
}

int zphys_num_traces (const zphys_world_t *w)
{
	return w->traces;
}

uint32_t zphys_hash (const zphys_world_t *w)
{
	uint32_t h = 2166136261u;
	int i, k;
	for (i = 0; i < w->numbodies; i++)
	{
		const zp_body_t *b = &w->bodies[i];
		const unsigned char *p;
		if (!b->active)
			continue;
		p = (const unsigned char *) b->x;
		for (k = 0; k < (int) (sizeof (float) * 13); k++)	/* x q v w */
			h = (h ^ p[k]) * 16777619u;
		h = (h ^ (uint32_t) b->sleeping) * 16777619u;
	}
	return h;
}
