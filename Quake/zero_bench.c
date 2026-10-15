/*
Zero Engine -- deterministic benchmark (GPL v2 or later)

z_bench [explosions] [frames]

Renders the current view spinning 360 degrees, exactly like timerefresh, but:
  - the particle field is rebuilt from a fixed random seed before every pass,
    so every pass draws exactly the same particles (no more "stress spawned a
    different amount this time" measurements);
  - game time does not advance, so nothing dies or moves between passes;
  - every frame is timed on its own (glFinish), giving average fps AND the
    1% low (99th percentile frame time), which is what players feel;
  - it runs four passes back to back: no particles (world cost), then
    z_batchparticles 0 (old immediate path), 2 (batched, no cull), 1 (batched + cull).

The difference between a pass and the "world" pass is the true particle cost.
*/

#include "quakedef.h"
#include "zero.h"

extern cvar_t z_batchparticles, z_partstress, z_boom;
extern int zpart_drawn, zpart_skipped;
int Zero_BenchSpreadParticles (float dt);
int Zero_NumParticles (void);
void R_ClearParticles (void);
void R_ParticleExplosion (vec3_t org);

#define ZB_MAXFRAMES	1024


static int ZB_CompareDouble (const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return (x > y) - (x < y);
}

static int ZB_SpawnField (int explosions)
{
	int		i;
	float	ang;
	vec3_t	org;

	R_ClearParticles ();
	if (explosions <= 0)
		return 0;
	srand (1337);	/* R_ParticleExplosion uses rand() for velocities and colors */
	for (i = 0; i < explosions; i++)
	{
		/* a ring around the player, so the spinning camera always faces some of it */
		ang = (float)i / explosions * 2.0f * M_PI;
		org[0] = r_refdef.vieworg[0] + cos (ang) * 220.0f;
		org[1] = r_refdef.vieworg[1] + sin (ang) * 220.0f;
		org[2] = r_refdef.vieworg[2] + ((i & 3) - 1.5f) * 24.0f;
		R_ParticleExplosion (org);
	}
	/* explosions start as a point; spread them deterministically by the velocity
	   they were given, as if 0.15 s had passed, so the field covers the screen */
	return Zero_BenchSpreadParticles (0.15f);
}

typedef struct
{
	const char	*name;
	int		batch;		/* z_batchparticles value, -1 = no particles */
	double	avg_fps, low1_fps, worst_ms;
	int		particles, drawn;
	int		nframes;
	double	total;
	long	drawnsum;
	double	times[ZB_MAXFRAMES];
} zbpass_t;

#define ZB_PASSES	4
#define ZB_ROUNDS	4
static zbpass_t zb_pass[ZB_PASSES];
static int	zb_numvis;

/* draw `count` frames of one pass; the yaw covers a full circle each round,
   shifted a little per round so the rounds do not repeat the exact same views */
static void ZB_RunChunk (zbpass_t *pass, int explosions, int count, int round)
{
	int		i;
	double	t0, dt;

	Cvar_SetValueQuick (&z_batchparticles, pass->batch < 0 ? 1 : pass->batch);
	pass->particles = ZB_SpawnField (pass->batch < 0 ? 0 : explosions);

	/* warm-up frame: state changes caused by switching passes are not timed */
	cl_numvisedicts = zb_numvis;
	GL_BeginRendering (&glx, &gly, &glwidth, &glheight);
	R_RenderView ();
	GL_EndRendering ();
	glFinish ();

	for (i = 0; i < count; i++)
	{
		cl_numvisedicts = zb_numvis;	/* see z_benchstages: efrags re-add static entities on every render */
		r_refdef.viewangles[1] = (i + round / (double)ZB_ROUNDS) / count * 360.0;
		t0 = Sys_DoubleTime ();
		GL_BeginRendering (&glx, &gly, &glwidth, &glheight);
		R_RenderView ();
		/* no buffer swap while timing: vsync / the compositor would quantize every
		   frame to the refresh rate and hide the real rendering cost */
		glFinish ();
		dt = Sys_DoubleTime () - t0;
		pass->times[pass->nframes++] = dt;
		pass->total += dt;
		if (pass->particles)
			pass->drawnsum += (pass->batch == 0) ? pass->particles : zpart_drawn;
	}
	GL_EndRendering ();	/* show the last frame so the screen is not frozen */
}

void Zero_Bench_f (void)
{
	static const char *names[ZB_PASSES] = {"world only", "old immediate (0)", "batched nocull (2)", "batched + cull (1)"};
	static const int batches[ZB_PASSES] = {-1, 0, 2, 1};
	int		i, r, k, explosions, frames, chunk;
	float	old_batch, old_stress, old_boom;
	vec3_t	old_angles;
	zbpass_t	*p;

	if (cls.state != ca_connected)
	{
		Con_Printf ("z_bench: load a map first\n");
		return;
	}
	explosions = (Cmd_Argc () > 1) ? atoi (Cmd_Argv (1)) : 24;
	frames = (Cmd_Argc () > 2) ? atoi (Cmd_Argv (2)) : 256;
	frames = CLAMP (ZB_ROUNDS * 8, frames, ZB_MAXFRAMES);
	chunk = frames / ZB_ROUNDS;
	frames = chunk * ZB_ROUNDS;

	old_batch = z_batchparticles.value;
	old_stress = z_partstress.value;
	old_boom = z_boom.value;
	VectorCopy (r_refdef.viewangles, old_angles);
	Cvar_SetValueQuick (&z_partstress, 0);
	Cvar_SetValueQuick (&z_boom, 0);	/* classic 1024-particle explosions: same field as all earlier runs */

	memset (zb_pass, 0, sizeof (zb_pass));
	zb_numvis = cl_numvisedicts;
	for (i = 0; i < ZB_PASSES; i++)
	{
		zb_pass[i].name = names[i];
		zb_pass[i].batch = batches[i];
	}

	/* interleave: every round runs all passes, starting with a different one,
	   so warming up / throttling / background noise hits every pass equally */
	for (r = 0; r < ZB_ROUNDS; r++)
		for (k = 0; k < ZB_PASSES; k++)
			ZB_RunChunk (&zb_pass[(k + r) % ZB_PASSES], explosions, chunk, r);

	for (i = 0; i < ZB_PASSES; i++)
	{
		p = &zb_pass[i];
		qsort (p->times, p->nframes, sizeof (double), ZB_CompareDouble);
		p->avg_fps = p->nframes / p->total;
		p->low1_fps = 1.0 / p->times[(int)(p->nframes * 0.99)];
		p->worst_ms = p->times[p->nframes - 1] * 1000.0;
		p->drawn = (int)(p->drawnsum / p->nframes);
	}

	Con_Printf ("\nZero bench: %d explosions, %d frames x %d passes (%d interleaved rounds), %dx%d, max particles %d\n",
		explosions, frames, ZB_PASSES, ZB_ROUNDS, glwidth, glheight, Zero_NumParticles ());
	Con_Printf ("pass                avg fps  1%%low  worst ms  particles  drawn  cost ms\n");
	for (i = 0; i < ZB_PASSES; i++)
	{
		p = &zb_pass[i];
		Con_Printf ("%-18s %8.1f %6.1f %9.2f %10d %6d %8.3f\n",
			p->name, p->avg_fps, p->low1_fps, p->worst_ms, p->particles, p->drawn,
			1000.0 / p->avg_fps - 1000.0 / zb_pass[0].avg_fps);
	}
	Con_Printf ("cost ms = extra milliseconds per frame compared to the world-only pass (render only, no swap/vsync)\n");

	/* leave the scene as it was */
	cl_numvisedicts = zb_numvis;
	R_ClearParticles ();
	VectorCopy (old_angles, r_refdef.viewangles);
	Cvar_SetValueQuick (&z_batchparticles, old_batch);
	Cvar_SetValueQuick (&z_partstress, old_stress);
	Cvar_SetValueQuick (&z_boom, old_boom);
}
