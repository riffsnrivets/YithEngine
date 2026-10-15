/*
Zero Engine -- render stage profiler (GPL v2 or later)

z_benchstages [frames]

Spins the camera like timerefresh and reports, for every stage of R_RenderScene,
  - CPU ms: time the engine spends issuing the work (matters on weak CPUs),
  - GPU ms: time the graphics card spends executing it (GL_ARB_timer_query;
    shown as "n/a" on hardware without timer queries).
This tells where a frame actually goes on a given machine, so optimisation work
can aim at the real bottleneck instead of a guess.
*/

#include "quakedef.h"
#include "zero.h"

extern int zp_world_draws;
int Zero_NumLightmaps (void);

#ifndef GL_TIMESTAMP
#define GL_TIMESTAMP			0x8E28
#endif
#ifndef GL_QUERY_RESULT
#define GL_QUERY_RESULT			0x8866
#endif

typedef void (APIENTRY *zGenQueries_t) (GLsizei n, GLuint *ids);
typedef void (APIENTRY *zQueryCounter_t) (GLuint id, GLenum target);
typedef void (APIENTRY *zGetQueryObjectui64v_t) (GLuint id, GLenum pname, unsigned long long *params);

static zGenQueries_t		qglGenQueries;
static zQueryCounter_t		qglQueryCounter;
static zGetQueryObjectui64v_t	qglGetQueryObjectui64v;
static qboolean	zp_gpu_ok, zp_gpu_checked;

static const char *zp_names[ZP_NUMSTAGES] = {
	"view setup/vis", "scene setup+sky", "world", "shadows", "opaque entities", "water / liquids",
	"alpha entities", "dlights", "particles", "view model", "debug overlays", "scale/post"
};

int		zp_active;		/* checked by Zero_ProfStage: one int compare when off */
static GLuint	zp_queries[ZP_NUMSTAGES + 1];
static double	zp_cpu_mark[ZP_NUMSTAGES + 1];
static double	zp_cpu_sum[ZP_NUMSTAGES], zp_gpu_sum[ZP_NUMSTAGES];
static int	zp_draw_mark[ZP_NUMSTAGES + 1];
static double	zp_draw_sum[ZP_NUMSTAGES];

static void ZP_CheckGPU (void)
{
	if (zp_gpu_checked)
		return;
	zp_gpu_checked = true;
	qglGenQueries = (zGenQueries_t) SDL_GL_GetProcAddress ("glGenQueries");
	qglQueryCounter = (zQueryCounter_t) SDL_GL_GetProcAddress ("glQueryCounter");
	qglGetQueryObjectui64v = (zGetQueryObjectui64v_t) SDL_GL_GetProcAddress ("glGetQueryObjectui64v");
	{
		const char	*ext = (const char *) glGetString (GL_EXTENSIONS);
		const char	*ver = (const char *) glGetString (GL_VERSION);
		int		major = 0, minor = 0;
		if (ver)
			sscanf (ver, "%d.%d", &major, &minor);
		zp_gpu_ok = qglGenQueries && qglQueryCounter && qglGetQueryObjectui64v
			&& ((ext && strstr (ext, "GL_ARB_timer_query")) || major > 3 || (major == 3 && minor >= 3));
	}
	if (zp_gpu_ok)
		qglGenQueries (ZP_NUMSTAGES + 1, zp_queries);
}

/* called from R_RenderScene at the start of every stage (and once with ZP_NUMSTAGES at the end) */
void Zero_ProfStageMark (int stage)
{
	zp_cpu_mark[stage] = Sys_DoubleTime ();
	zp_draw_mark[stage] = zp_world_draws;
	if (zp_gpu_ok)
		qglQueryCounter (zp_queries[stage], GL_TIMESTAMP);
}

static void ZP_Collect (void)
{
	int		i;
	unsigned long long	t[ZP_NUMSTAGES + 1];

	for (i = 0; i < ZP_NUMSTAGES; i++)
	{
		zp_cpu_sum[i] += zp_cpu_mark[i + 1] - zp_cpu_mark[i];
		zp_draw_sum[i] += zp_draw_mark[i + 1] - zp_draw_mark[i];
	}
	if (!zp_gpu_ok)
		return;
	for (i = 0; i <= ZP_NUMSTAGES; i++)
		qglGetQueryObjectui64v (zp_queries[i], GL_QUERY_RESULT, &t[i]);
	for (i = 0; i < ZP_NUMSTAGES; i++)
		zp_gpu_sum[i] += (double)(t[i + 1] - t[i]) * 1e-9;
}

void Zero_BenchStages_f (void)
{
	int		i, frames, numvis;
	double	cpu_total = 0, gpu_total = 0, t0, wall = 0;
	vec3_t	old_angles;

	if (cls.state != ca_connected)
	{
		Con_Printf ("z_benchstages: load a map first\n");
		return;
	}
	frames = (Cmd_Argc () > 1) ? atoi (Cmd_Argv (1)) : 256;
	frames = CLAMP (8, frames, 4096);
	zp_world_draws = 0;
	ZP_CheckGPU ();
	memset (zp_cpu_sum, 0, sizeof (zp_cpu_sum));
	memset (zp_gpu_sum, 0, sizeof (zp_gpu_sum));
	memset (zp_draw_sum, 0, sizeof (zp_draw_sum));
	VectorCopy (r_refdef.viewangles, old_angles);

	numvis = cl_numvisedicts;
	for (i = 0; i < frames; i++)
	{
		/* static entities are appended to cl_visedicts on every render (efrags); without
		   a real client frame in between they would pile up, so restore the count */
		cl_numvisedicts = numvis;
		r_refdef.viewangles[1] = i / (double)frames * 360.0;
		t0 = Sys_DoubleTime ();
		zp_active = 1;
		GL_BeginRendering (&glx, &gly, &glwidth, &glheight);
		R_RenderView ();
		zp_active = 0;
		glFinish ();	/* no swap: vsync would quantize the timings */
		wall += Sys_DoubleTime () - t0;
		ZP_Collect ();
	}
	GL_EndRendering ();
	cl_numvisedicts = numvis;
	VectorCopy (old_angles, r_refdef.viewangles);

	Con_Printf ("\nZero stage profile: %d frames, %dx%d, %s\n", frames, glwidth, glheight,
		zp_gpu_ok ? "GPU timer queries on" : "no GPU timer queries (CPU only)");
	Con_Printf ("stage               CPU ms   GPU ms  brush draws\n");
	for (i = 0; i < ZP_NUMSTAGES; i++)
	{
		cpu_total += zp_cpu_sum[i];
		gpu_total += zp_gpu_sum[i];
		if (zp_gpu_ok)
			Con_Printf ("%-17s %8.3f %8.3f %8.1f\n", zp_names[i], zp_cpu_sum[i] * 1000 / frames, zp_gpu_sum[i] * 1000 / frames, zp_draw_sum[i] / frames);
		else
			Con_Printf ("%-17s %8.3f      n/a %8.1f\n", zp_names[i], zp_cpu_sum[i] * 1000 / frames, zp_draw_sum[i] / frames);
	}
	Con_Printf ("%-17s %8.3f %8.3f\n", "scene total", cpu_total * 1000 / frames, gpu_total * 1000 / frames);
	Con_Printf ("world draw calls per frame: %.1f (lightmap pages %d, page %dx%d)\n",
		zp_world_draws / (double)frames, Zero_NumLightmaps (), LMBLOCK_WIDTH, LMBLOCK_HEIGHT);
	Con_Printf ("whole frame %.3f ms (%.1f fps, includes 2D and the wait for the GPU)\n",
		wall * 1000 / frames, frames / wall);
}
