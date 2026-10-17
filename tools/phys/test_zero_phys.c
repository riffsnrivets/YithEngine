/* Zero Engine -- zero_phys tests (GPL v2 or later)
   cc -std=c99 -O2 -Wall -Wextra -I../../Quake test_zero_phys.c ../../Quake/zero_phys.c -lm */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include "zero_phys.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ---- fake world: union of solid half-spaces  n.p < d ---- */
typedef struct { float n[3], d; } hs_t;
typedef struct { hs_t hs[8]; int num; } fakeworld_t;

static float dot3 (const float *a, const float *b) { return a[0]*b[0] + a[1]*b[1] + a[2]*b[2]; }

static int solid (const fakeworld_t *fw, const float *p)
{
	int i;
	for (i = 0; i < fw->num; i++)
		if (dot3 (fw->hs[i].n, p) < fw->hs[i].d)
			return 1;
	return 0;
}

static void fake_trace (void *user, const float s[3], const float e[3], zphys_hit_t *out)
{
	const fakeworld_t *fw = (const fakeworld_t *) user;
	float best = 1;
	int i, bi = -1;
	memset (out, 0, sizeof (*out));
	out->fraction = 1;
	if (solid (fw, s))
	{
		out->startsolid = 1;
		return;
	}
	for (i = 0; i < fw->num; i++)
	{
		float ds = dot3 (fw->hs[i].n, s) - fw->hs[i].d, de = dot3 (fw->hs[i].n, e) - fw->hs[i].d;
		if (de < 0 && ds >= 0)
		{
			float t = ds / (ds - de);
			if (t < best) { best = t; bi = i; }
		}
	}
	out->fraction = best;
	for (i = 0; i < 3; i++)
		out->endpos[i] = s[i] + (e[i] - s[i]) * best;
	if (bi >= 0)
		memcpy (out->normal, fw->hs[bi].n, sizeof (out->normal));
}

static fakeworld_t room;	/* floor z=0, walls at +-512 */

static void make_room (void)
{
	room.num = 0;
#define HS(x,y,z,dd) do { room.hs[room.num].n[0]=x; room.hs[room.num].n[1]=y; room.hs[room.num].n[2]=z; room.hs[room.num].d=dd; room.num++; } while (0)
	HS (0, 0, 1, 0);
	HS (1, 0, 0, -512); HS (-1, 0, 0, -512);
	HS (0, 1, 0, -512); HS (0, -1, 0, -512);
}

static int fails, passes;
static void check (const char *what, int ok, const char *detail)
{
	printf ("  %-58s %s  %s\n", what, ok ? "ok" : "FAILED", detail);
	if (ok) passes++; else fails++;
}

static zphys_world_t *new_world (int nb, int nj, void **mem, fakeworld_t *fw)
{
	size_t sz = zphys_world_size (nb, nj);
	zphys_world_t *w;
	*mem = malloc (sz);
	w = zphys_world_init (*mem, sz, nb, nj);
	zphys_set_world (w, fake_trace, fw, NULL);
	return w;
}

static const float q_ident[4] = {0, 0, 0, 1};

/* quaternion turning +X onto dir */
static void quat_from_x (const float *dir, float *q)
{
	float d[3], l, c;
	l = sqrtf (dot3 (dir, dir));
	d[0] = dir[0] / l; d[1] = dir[1] / l; d[2] = dir[2] / l;
	c = d[0];
	if (c < -0.9999f) { q[0] = 0; q[1] = 0; q[2] = 1; q[3] = 0; return; }
	/* axis = x cross d = (0, -d2, d1) */
	q[0] = 0; q[1] = -d[2]; q[2] = d[1]; q[3] = 1 + c;
	l = sqrtf (q[1]*q[1] + q[2]*q[2] + q[3]*q[3]);
	q[1] /= l; q[2] /= l; q[3] /= l;
}

static int capsule_between (zphys_world_t *w, const float *a, const float *b, float r, float mass)
{
	float c[3], d[3], q[4], size[3];
	int i;
	for (i = 0; i < 3; i++) { c[i] = (a[i] + b[i]) * 0.5f; d[i] = b[i] - a[i]; }
	quat_from_x (d, q);
	size[0] = r;
	size[1] = sqrtf (dot3 (d, d)) * 0.5f;
	size[2] = 0;
	return zphys_add_body (w, ZPHYS_CAPSULE, size, mass, c, q);
}

static void qrot (const float *q, const float *v, float *o)
{
	float t[3], u[3];
	t[0] = 2 * (q[1]*v[2] - q[2]*v[1]); t[1] = 2 * (q[2]*v[0] - q[0]*v[2]); t[2] = 2 * (q[0]*v[1] - q[1]*v[0]);
	u[0] = q[1]*t[2] - q[2]*t[1]; u[1] = q[2]*t[0] - q[0]*t[2]; u[2] = q[0]*t[1] - q[1]*t[0];
	o[0] = v[0] + q[3]*t[0] + u[0]; o[1] = v[1] + q[3]*t[1] + u[1]; o[2] = v[2] + q[3]*t[2] + u[2];
}
static void qunrot (const float *q, const float *v, float *o)
{
	float c[4] = {-q[0], -q[1], -q[2], q[3]};
	qrot (c, v, o);
}

/* ---- ragdoll: 15 parts, standing at `at`, feet at at.z ---- */
typedef struct { int a, b; float la[3], lb[3]; float swing; } rjoint_t;
typedef struct { int body[15]; rjoint_t j[14]; int nj; } ragdoll_t;

static void rag_joint (zphys_world_t *w, ragdoll_t *r, int a, int b, const float *anchor, const float *axis, float swing, float tmin, float tmax)
{
	float pa[3], qa[4], pb[3], qb[4];
	zphys_add_joint (w, r->body[a], r->body[b], anchor, axis, swing, tmin, tmax);
	zphys_get_body (w, r->body[a], pa, qa, NULL);
	zphys_get_body (w, r->body[b], pb, qb, NULL);
	r->j[r->nj].a = r->body[a];
	r->j[r->nj].b = r->body[b];
	qunrot (qa, axis, r->j[r->nj].la);
	qunrot (qb, axis, r->j[r->nj].lb);
	r->j[r->nj].swing = swing;
	r->nj++;
}

static void make_ragdoll (zphys_world_t *w, ragdoll_t *r, const float *at)
{
#define P(x,y,z) {at[0]+(x), at[1]+(y), at[2]+(z)}
	float pel0[3] = P(0,0,38), pel1[3] = P(0,0,52), ch0[3] = P(0,0,55), ch1[3] = P(0,0,68), head[3] = P(0,0,77);
	float size[3] = {6, 0, 0};
	int s;
	memset (r, 0, sizeof (*r));
	r->body[0] = capsule_between (w, pel0, pel1, 8, 15);
	r->body[1] = capsule_between (w, ch0, ch1, 9, 20);
	r->body[2] = zphys_add_body (w, ZPHYS_SPHERE, size, 5, head, q_ident);
	for (s = 0; s < 2; s++)
	{
		float y = s ? -1.0f : 1.0f;
		float u0[3] = P(0, y*13, 66), u1[3] = P(0, y*26, 66), f0[3] = P(0, y*27.5f, 66), f1[3] = P(0, y*40, 66);
		float hnd[3] = P(0, y*44, 66), t0[3] = P(0, y*5, 36), t1[3] = P(0, y*5, 22), c0[3] = P(0, y*5, 20.5f), c1[3] = P(0, y*5, 6);
		float foot[3] = P(2, y*5, 3), hs[3] = {2.5f, 0, 0}, fs[3] = {3, 0, 0};
		float ax_arm[3] = {0, y, 0}, ax_leg[3] = {0, 0, -1};
		float sh[3] = P(0, y*12, 66), el[3] = P(0, y*26.75f, 66), wr[3] = P(0, y*41.5f, 66);
		float hip[3] = P(0, y*5, 37), kn[3] = P(0, y*5, 21.25f), an[3] = P(0, y*5, 4.5f);
		int base = 3 + s * 6;
		r->body[base + 0] = capsule_between (w, u0, u1, 3.5f, 3);
		r->body[base + 1] = capsule_between (w, f0, f1, 3, 2);
		r->body[base + 2] = zphys_add_body (w, ZPHYS_SPHERE, hs, 0.6f, hnd, q_ident);
		r->body[base + 3] = capsule_between (w, t0, t1, 5.5f, 9);
		r->body[base + 4] = capsule_between (w, c0, c1, 4.5f, 4.5f);
		r->body[base + 5] = zphys_add_body (w, ZPHYS_SPHERE, fs, 1.2f, foot, q_ident);
		rag_joint (w, r, 1, base + 0, sh, ax_arm, 80, -45, 45);
		rag_joint (w, r, base + 0, base + 1, el, ax_arm, 70, -10, 10);
		rag_joint (w, r, base + 1, base + 2, wr, ax_arm, 40, -30, 30);
		rag_joint (w, r, 0, base + 3, hip, ax_leg, 60, -20, 20);
		rag_joint (w, r, base + 3, base + 4, kn, ax_leg, 70, -5, 5);
		rag_joint (w, r, base + 4, base + 5, an, ax_leg, 30, -10, 10);
	}
	{
		float wa[3] = P(0,0,53.5f), ne[3] = P(0,0,71.5f), up[3] = {0, 0, 1};
		rag_joint (w, r, 0, 1, wa, up, 30, -20, 20);
		rag_joint (w, r, 1, 2, ne, up, 40, -60, 60);
	}
#undef P
}

static float rag_worst_swing (zphys_world_t *w, const ragdoll_t *r)
{
	float worst = 0;
	int i;
	for (i = 0; i < r->nj; i++)
	{
		float pa[3], qa[4], pb[3], qb[4], a1[3], a2[3], d, ang;
		zphys_get_body (w, r->j[i].a, pa, qa, NULL);
		zphys_get_body (w, r->j[i].b, pb, qb, NULL);
		qrot (qa, r->j[i].la, a1);
		qrot (qb, r->j[i].lb, a2);
		d = dot3 (a1, a2);
		d = d > 1 ? 1 : d < -1 ? -1 : d;
		ang = acosf (d) * 180.0f / (float) M_PI - r->j[i].swing;
		if (ang > worst) worst = ang;
	}
	return worst;
}

static double now_ms (void)
{
	struct timespec ts;
	clock_gettime (CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

int main (void)
{
	void		*mem;
	zphys_world_t	*w;
	char		buf[160];
	const float	dt = 1.0f / 60.0f;
	int		i, k, s;

	make_room ();
	printf ("zero_phys tests\n");

	/* 1. box falls and rests */
	{
		float size[3] = {16, 16, 16}, pos[3] = {0, 0, 100}, p[3], q[4];
		int b, sl = 0, slept_at = -1;
		float lowest = 1e9f;
		w = new_world (8, 0, &mem, &room);
		b = zphys_add_body (w, ZPHYS_BOX, size, 10, pos, q_ident);
		for (i = 0; i < 300; i++)
		{
			zphys_step (w, dt);
			zphys_get_body (w, b, p, q, &sl);
			if (p[2] < lowest) lowest = p[2];
			if (sl && slept_at < 0) slept_at = i;
		}
		snprintf (buf, sizeof buf, "rest z %.2f (16), lowest %.2f, asleep after %.2f s", p[2], lowest, slept_at * dt);
		check ("1. falling box comes to rest on the floor", fabsf (p[2] - 16) < 0.5f && lowest > 15.5f && slept_at >= 0, buf);
		free (mem);
	}

	/* 2. stack of five boxes */
	{
		float size[3] = {16, 16, 16}, p[3], q[4];
		int b[5];
		w = new_world (8, 0, &mem, &room);
		for (k = 0; k < 5; k++)
		{
			float pos[3] = {0, 0, 16 + 32.5f * k};
			b[k] = zphys_add_body (w, ZPHYS_BOX, size, 10, pos, q_ident);
		}
		for (i = 0; i < 300; i++)
			zphys_step (w, dt);
		zphys_get_body (w, b[4], p, q, NULL);
		snprintf (buf, sizeof buf, "top box at (%.1f %.1f %.1f), expected z ~144, awake %d", p[0], p[1], p[2], zphys_num_awake (w));
		check ("2. five stacked boxes stay standing for 5 s", p[2] > 138 && fabsf (p[0]) < 4 && fabsf (p[1]) < 4, buf);
		free (mem);
	}

	/* 3. sphere rolls down a 20 degree ramp */
	{
		fakeworld_t ramp;
		float a = 20 * (float) M_PI / 180, size[3] = {10, 0, 0}, p[3], v[3], av[3];
		int b;
		ramp.num = 1;
		ramp.hs[0].n[0] = sinf (a); ramp.hs[0].n[1] = 0; ramp.hs[0].n[2] = cosf (a); ramp.hs[0].d = 0;
		w = new_world (4, 0, &mem, &ramp);
		{
			float pos[3] = {0, 0, 0};
			pos[0] = ramp.hs[0].n[0] * 10.5f; pos[2] = ramp.hs[0].n[2] * 10.5f;
			b = zphys_add_body (w, ZPHYS_SPHERE, size, 5, pos, q_ident);
		}
		for (i = 0; i < 120; i++)
			zphys_step (w, dt);
		zphys_get_body (w, b, p, NULL, NULL);
		zphys_get_velocity (w, b, v, av);
		snprintf (buf, sizeof buf, "moved x %.0f, speed %.0f, spin %.1f rad/s (roll needs ~speed/r = %.1f)", p[0], sqrtf (dot3 (v, v)), sqrtf (dot3 (av, av)), sqrtf (dot3 (v, v)) / 10);
		check ("3. sphere rolls (not slides) down a ramp", fabsf (p[0]) > 150 && sqrtf (dot3 (av, av)) > 0.5f * sqrtf (dot3 (v, v)) / 10, buf);
		free (mem);
	}

	/* 4. ten capsule chain hanging from a fixed point: no energy gain, no explosion */
	{
		float anchor[3] = {0, 0, 400}, size[3] = {4, 0, 0}, top = -1e9f, maxlen = 0;
		int b[11];
		fakeworld_t none = {{{{0,0,1},-100000}}, 1};
		w = new_world (16, 16, &mem, &none);
		b[0] = zphys_add_body (w, ZPHYS_SPHERE, size, 0, anchor, q_ident);	/* static */
		for (k = 0; k < 10; k++)
		{
			float p0[3] = {12.0f * k, 0, 400}, p1[3] = {12.0f * k + 12, 0, 400}, ax[3] = {1, 0, 0};
			b[k + 1] = capsule_between (w, p0, p1, 2, 1);
			zphys_add_joint (w, b[k], b[k + 1], p0, ax, -1, 1, -1);
		}
		for (i = 0; i < 600; i++)
		{
			float p[3], p2[3];
			zphys_step (w, dt);
			zphys_get_body (w, b[10], p, NULL, NULL);
			if (i > 60 && p[2] > top) top = p[2];
			for (k = 1; k < 10; k++)
			{
				float d[3];
				zphys_get_body (w, b[k], p, NULL, NULL);
				zphys_get_body (w, b[k + 1], p2, NULL, NULL);
				d[0] = p2[0] - p[0]; d[1] = p2[1] - p[1]; d[2] = p2[2] - p[2];
				if (sqrtf (dot3 (d, d)) > maxlen) maxlen = sqrtf (dot3 (d, d));
			}
		}
		snprintf (buf, sizeof buf, "tail never above start (top %.1f <= 400), link length max %.2f (12)", top, maxlen);
		check ("4. 10-capsule chain swings without gaining energy", top <= 401 && maxlen < 13.0f, buf);
		free (mem);
	}

	/* 5. ragdoll falls, keeps joint limits, sleeps */
	{
		ragdoll_t r;
		float at[3] = {0, 0, 60}, worst = 0, p[3];
		int slept_at = -1;
		w = new_world (32, 32, &mem, &room);
		make_ragdoll (w, &r, at);
		{
			float imp[3] = {900, 300, 0}, where[3] = {0, 0, 128};
			zphys_apply_impulse (w, r.body[1], imp, where);	/* a shove to the chest */
		}
		for (i = 0; i < 360; i++)
		{
			float ws;
			zphys_step (w, dt);
			ws = rag_worst_swing (w, &r);
			if (ws > worst) worst = ws;
			if (slept_at < 0 && zphys_num_awake (w) == 0)
				slept_at = i;
			if (getenv ("ZP_VERBOSE") && i % 30 == 0)
			{
				float vmax = 0, wmax = 0, v[3], av[3];
				for (k = 0; k < 15; k++)
				{
					zphys_get_velocity (w, r.body[k], v, av);
					if (sqrtf (dot3 (v, v)) > vmax) vmax = sqrtf (dot3 (v, v));
					if (sqrtf (dot3 (av, av)) > wmax) wmax = sqrtf (dot3 (av, av));
				}
				printf ("    t %.1f awake %d vmax %.2f wmax %.2f\n", i * dt, zphys_num_awake (w), vmax, wmax);
			}
		}
		zphys_get_body (w, r.body[2], p, NULL, NULL);
		snprintf (buf, sizeof buf, "worst cone overshoot %.1f deg, asleep after %.2f s, head z %.1f", worst, slept_at * dt, p[2]);
		check ("5. 15-part ragdoll: limits hold (<8 deg), lands, sleeps", worst < 8 && slept_at >= 0 && slept_at * dt < 5.0f && p[2] > 0 && p[2] < 30, buf);
		free (mem);
	}

	/* 6. determinism and cost: 4 ragdolls + 4 boxes = 64 bodies, 56 joints */
	{
		uint32_t h[2];
		double t0, worst_ms = 0, total = 0;
		int frames = 240;
		for (s = 0; s < 2; s++)
		{
			ragdoll_t r[4];
			w = new_world (64, 64, &mem, &room);
			for (k = 0; k < 4; k++)
			{
				float at[3] = {-150.0f + 100 * k, 0, 40.0f + 10 * k}, size[3] = {12, 12, 12}, bp[3] = {-150.0f + 100 * k, 60, 80};
				make_ragdoll (w, &r[k], at);
				zphys_add_body (w, ZPHYS_BOX, size, 8, bp, q_ident);
			}
			for (i = 0; i < frames; i++)
			{
				t0 = now_ms ();
				zphys_step (w, dt);
				t0 = now_ms () - t0;
				if (s == 1 && i < 60) { total += t0; if (t0 > worst_ms) worst_ms = t0; }
			}
			h[s] = zphys_hash (w);
			free (mem);
		}
		snprintf (buf, sizeof buf, "hash %08x / %08x", h[0], h[1]);
		check ("6a. same scene twice gives the same state", h[0] == h[1], buf);
		snprintf (buf, sizeof buf, "awake phase: %.3f ms/step avg, %.3f worst (64 bodies, 56 joints)", total / 60, worst_ms);
		check ("6b. 64 bodies + 56 joints: avg step under 0.75 ms (shared CPU, noisy)", total / 60 < 0.75, buf);
	}

	/* 7. muscle drive holds an arm up against gravity; without it the arm hangs */
	{
		float sag[2];
		for (s = 0; s < 2; s++)
		{
			fakeworld_t none = {{{{0,0,1},-100000}}, 1};
			float base[3] = {0, 0, 200}, size[3] = {4, 0, 0}, p0[3] = {0, 0, 200}, p1[3] = {40, 0, 200}, ax[3] = {1, 0, 0}, ident[4] = {0, 0, 0, 1}, p[3];
			int a, b, j;
			w = new_world (4, 4, &mem, &none);
			a = zphys_add_body (w, ZPHYS_SPHERE, size, 0, base, q_ident);
			b = capsule_between (w, p0, p1, 3, 3);
			zphys_add_joint (w, a, b, p0, ax, -1, 1, -1);
			j = zphys_find_joint (w, a, b);
			if (s == 0)
				zphys_joint_drive (w, j, ident, 0.25f, 6.0f);
			for (i = 0; i < 180; i++)
				zphys_step (w, dt);
			zphys_get_body (w, b, p, NULL, NULL);
			sag[s] = 200 - p[2];
			free (mem);
		}
		snprintf (buf, sizeof buf, "arm centre sags %.1f units with muscle, %.1f without", sag[0], sag[1]);
		check ("7. joint drive (muscle tone) holds a pose against gravity", sag[0] < 6 && sag[1] > 15, buf);
	}

	printf ("zero_phys: %d passed, %d failed\n", passes, fails);
	return fails ? 1 : 0;
}
