/*
Zero Engine -- quality / scalability layer
Copyright (C) 2026 Quake Zero project

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

What lives here
  * z_fogcull       "Turok fog": linear distance fog whose far end is also the
                    far clip plane AND a CPU cull distance for world leafs,
                    surfaces and entities. Geometry behind the fog is never sent.
  * z_quality       quality tier 0..3 (0 = potato, 3 = high). Each tier writes a
                    small set of existing cvars, so everything stays tweakable.
  * z_autoquality   adaptive: measures real frame times and steps the tier down
                    (fast) or up (slow, with hysteresis) to hold z_targetfps.
                    The first tier is guessed from the GL renderer string.
  * z_particles     0..1 fraction of particles actually spawned.
*/

#include "quakedef.h"
#include "zero.h"
#include "q_ctype.h"
#include "glquake.h"

extern cvar_t	r_scale;

cvar_t	z_fogcull = {"z_fogcull", "0", CVAR_ARCHIVE};
cvar_t	z_fogcull_dist = {"z_fogcull_dist", "2048", CVAR_ARCHIVE};
cvar_t	z_fogcull_start = {"z_fogcull_start", "0.3", CVAR_ARCHIVE};	// fraction of dist where fog begins
cvar_t	z_fogcull_color = {"z_fogcull_color", "0.10 0.11 0.13", CVAR_ARCHIVE};	// used when the map has no fog
cvar_t	z_quality = {"z_quality", "3", CVAR_ARCHIVE};
cvar_t	z_autoquality = {"z_autoquality", "1", CVAR_ARCHIVE};
cvar_t	z_shadow_dist = {"z_shadow_dist", "768", CVAR_ARCHIVE};	/* r_shadows only within this distance, 0 = unlimited */
cvar_t	z_liquidalpha = {"z_liquidalpha", "1", CVAR_ARCHIVE};	/* 0 = liquids opaque (cheapest), 1 = map/cvar alpha */
cvar_t	z_targetfps = {"z_targetfps", "60", CVAR_ARCHIVE};
cvar_t	z_particles = {"z_particles", "1", CVAR_ARCHIVE};
cvar_t	z_rendermode = {"z_rendermode", "1", CVAR_ARCHIVE};
cvar_t	z_addparticles = {"z_addparticles", "0", CVAR_ARCHIVE};
cvar_t	z_glow_dist = {"z_glow_dist", "256", CVAR_ARCHIVE};
cvar_t	z_boom = {"z_boom", "2", CVAR_ARCHIVE};
cvar_t	z_boom_shake = {"z_boom_shake", "1", CVAR_ARCHIVE};
cvar_t	z_ps1 = {"z_ps1", "0", CVAR_ARCHIVE};			// PS1 look: vertex snap + affine textures + 15-bit dither
cvar_t	z_ps1_res = {"z_ps1_res", "240", CVAR_ARCHIVE};		// vertical snap resolution
cvar_t	z_ps1_depth = {"z_ps1_depth", "31", CVAR_ARCHIVE};	// colour levels per channel (31 = 15-bit)
cvar_t	z_showquality = {"z_showquality", "0", CVAR_NONE};

static int	z_tier_applied = -1;
cvar_t z_lod = {"z_lod", "1", CVAR_ARCHIVE};
cvar_t z_lod1_px = {"z_lod1_px", "48", CVAR_ARCHIVE};
cvar_t z_lod2_px = {"z_lod2_px", "20", CVAR_ARCHIVE};
cvar_t z_lod_cheap_px = {"z_lod_cheap_px", "12", CVAR_ARCHIVE};
cvar_t z_lod_debug = {"z_lod_debug", "0", CVAR_NONE};
cvar_t z_lod_hyst = {"z_lod_hyst", "0.15", CVAR_ARCHIVE};

float Zero_LODThresholdScale (void)
{
	static const float scales[4] = {2.0f, 1.5f, 1.25f, 1.0f};
	return scales[(int)CLAMP (0.0f, z_quality.value, 3.0f)];
}
static double	z_acc_time;		// seconds accumulated in the current measuring window
static int	z_acc_frames;
static int	z_good_windows;
static int	z_bad_windows;		// consecutive windows below target
static double	z_window_start;		// consecutive windows comfortably above target
static float	z_last_fps;
static int	z_guessed_tier = -1;
static char	z_renderer[256];

/* ------------------------------------------------------------------ fog cull */

qboolean Zero_FogCullActive (void)
{
	return z_fogcull.value != 0 && z_fogcull_dist.value > 64;
}

float Zero_FogCullDist (void)
{
	return Zero_FogCullActive () ? z_fogcull_dist.value : 0;
}

float Zero_FogCullStart (void)
{
	return z_fogcull_dist.value * CLAMP (0.0f, z_fogcull_start.value, 0.95f);
}

void Zero_FogCullColor (float *rgb)
{
	rgb[0] = rgb[1] = rgb[2] = 0.1f;
	sscanf (z_fogcull_color.string, "%f %f %f", &rgb[0], &rgb[1], &rgb[2]);
}

/*
true if the whole box lies beyond the fog wall (measured along the view
direction, like a far frustum plane). Called from R_CullBox.
*/
qboolean Zero_CullBoxDistance (const vec3_t mins, const vec3_t maxs)
{
	vec3_t	closest;
	int	i;

	if (!Zero_FogCullActive ())
		return false;
	// the corner of the box closest to the camera along vpn
	for (i = 0; i < 3; i++)
		closest[i] = (vpn[i] >= 0) ? mins[i] : maxs[i];
	return DotProduct (vpn, closest) - DotProduct (vpn, r_refdef.vieworg) > z_fogcull_dist.value;
}

/* ------------------------------------------------------------------ particles */

qboolean Zero_ParticleSkip (void)
{
	float f = z_particles.value;
	if (f >= 1)
		return false;
	if (f <= 0)
		return true;
	return (rand () & 1023) > (int)(f * 1023.0f);
}

/* ------------------------------------------------------------------ tiers */

typedef struct
{
	const char	*name;
	const char	*cmds;
} ztier_t;

static const ztier_t ztiers[4] =
{
	{ "0 potato",
	  "z_fogcull 1; z_fogcull_dist 1100; z_particles 0.25; z_liquidalpha 0; r_scale 2; r_dynamic 0; gl_flashblend 1; "
	  "r_shadows 0; r_lerpmodels 0; r_lerpmove 0; r_waterwarp 0; r_oldwater 1; r_particles 2; "
	  "gl_texturemode GL_NEAREST_MIPMAP_NEAREST; z_boom 0; z_dsp 1; z_skel_cheap 1; z_skel_animfps 15\n" },
	{ "1 low",
	  "z_liquidalpha 1; z_fogcull 1; z_fogcull_dist 1800; z_particles 0.5; r_scale 1; r_dynamic 0; gl_flashblend 1; "
	  "r_shadows 0; r_lerpmodels 1; r_lerpmove 1; r_waterwarp 0; r_oldwater 1; r_particles 2; "
	  "gl_texturemode GL_NEAREST_MIPMAP_LINEAR; z_boom 1; z_dsp 1; z_skel_cheap 0; z_skel_animfps 0\n" },
	{ "2 medium",
	  "z_liquidalpha 1; z_fogcull 0; z_particles 1; r_scale 1; r_dynamic 1; gl_flashblend 0; r_shadows 0; "
	  "r_lerpmodels 1; r_lerpmove 1; r_waterwarp 1; r_oldwater 0; r_particles 1; "
	  "gl_texturemode GL_NEAREST_MIPMAP_LINEAR; z_boom 2; z_dsp 2; z_skel_cheap 0; z_skel_animfps 0\n" },
	{ "3 high",
	  "z_liquidalpha 1; z_fogcull 0; z_particles 1; r_scale 1; r_dynamic 1; gl_flashblend 0; r_shadows 1; "
	  "r_lerpmodels 1; r_lerpmove 1; r_waterwarp 1; r_oldwater 0; r_particles 1; "
	  "gl_texturemode GL_NEAREST_MIPMAP_LINEAR; z_boom 2; z_dsp 2; z_skel_cheap 0; z_skel_animfps 0\n" },
};

static void Zero_ApplyTier (int tier, qboolean announce)
{
	tier = CLAMP (0, tier, 3);
	if (tier == z_tier_applied)
		return;
	z_tier_applied = tier;
	/* run the tier's settings next, not after everything already queued: appended to the end,
	   they waited behind the rest of a config file that used "wait" */
	Cbuf_InsertText (ztiers[tier].cmds);
	if (z_quality.value != tier)
		Cvar_SetValueQuick (&z_quality, tier);
	if (announce && z_last_fps > 0)
		Con_Printf ("Zero: quality tier %s (%.0f fps measured)\n", ztiers[tier].name, z_last_fps);
	else if (announce)
		Con_Printf ("Zero: quality tier %s\n", ztiers[tier].name);
	z_acc_time = 0;
	z_acc_frames = 0;
	z_good_windows = 0;
}

static void Zero_Quality_f (cvar_t *var)
{
	Zero_ApplyTier ((int)var->value, true);
}

/* picks a starting tier from the renderer name, before anything is measured */
void Zero_GuessTierFromRenderer (const char *renderer)
{
	int tier = 3;
	char lower[256];
	int i;

	if (!renderer)
		return;
	for (i = 0; renderer[i] && i < (int)sizeof(lower) - 1; i++)
		lower[i] = q_tolower (renderer[i]);
	lower[i] = 0;

	if (strstr (lower, "llvmpipe") || strstr (lower, "softpipe") || strstr (lower, "gdi generic") ||
	    strstr (lower, "swiftshader"))
		tier = 0;			// software rasteriser
	else if (strstr (lower, "mali") || strstr (lower, "adreno") || strstr (lower, "videocore") ||
		 strstr (lower, "powervr") || strstr (lower, "gma"))
		tier = 1;			// phones, Raspberry Pi, old Intel
	else if (strstr (lower, "intel"))
		tier = 2;
	z_guessed_tier = tier;
	q_strlcpy (z_renderer, renderer, sizeof(z_renderer));
}

/*
called once per rendered frame with the time the frame actually spent working
(simulation + rendering + swap), so an fps cap (host_maxfps) or idle sleep does not
hide the headroom. 'fps' below is therefore the fps the machine COULD reach.
measures in 2 second windows; steps down at once when below 90% of target,
steps up only after 3 windows above 150% of target (avoids see-sawing).
*/
void Zero_Frame (double frametime)
{
	static struct qmodel_s *lastworld;
	static double warmup_until;
	float fps, target;

	R_AliasLODStats ();

	if (z_tier_applied < 0)
	{
		if (z_autoquality.value && z_guessed_tier >= 0)
		{
			Con_Printf ("Zero: renderer \"%s\" -> starting tier %d\n", z_renderer, z_guessed_tier);
			Zero_ApplyTier (z_guessed_tier, false);
		}
		else
			Zero_ApplyTier ((int)z_quality.value, false);
	}
	if (!z_autoquality.value || cls.state != ca_connected || !cl.worldmodel || cls.signon < SIGNONS ||
	    frametime <= 0 || frametime > 0.5)
		return;
	if (cl.worldmodel != lastworld)		// new map: ignore loading hitches for 3 seconds
	{
		lastworld = cl.worldmodel;
		warmup_until = realtime + 3;
		z_acc_time = 0;
		z_acc_frames = 0;
	}
	if (realtime < warmup_until)
		return;

	z_acc_time += frametime;
	z_acc_frames++;
	if (z_acc_frames < 2 || realtime - z_window_start < 2.0)
	{
		if (z_acc_frames == 1)
			z_window_start = realtime;
		return;
	}

	fps = z_acc_frames / z_acc_time;
	z_last_fps = fps;
	z_acc_time = 0;
	z_acc_frames = 0;
	target = q_max (15.0f, z_targetfps.value);

	if (fps < target * 0.9f && z_tier_applied > 0)
	{
		/* review (ChatGPT): one bad window (a fight, a hitch) must not cost quality;
		   step down only after two consecutive slow windows */
		z_good_windows = 0;
		if (++z_bad_windows >= 2)
		{
			z_bad_windows = 0;
			Zero_ApplyTier (z_tier_applied - 1, true);
		}
		return;
	}
	z_bad_windows = 0;
	if (fps > target * 1.5f && z_tier_applied < 3)
	{
		if (++z_good_windows >= 3)
			Zero_ApplyTier (z_tier_applied + 1, true);
	}
	else
		z_good_windows = 0;
}

static void Zero_Status_f (void)
{
	Con_Printf ("tier %s, autoquality %s, target %.0f fps, capacity %.0f fps (work time, ignores fps cap)\n",
		z_tier_applied >= 0 ? ztiers[z_tier_applied].name : "?",
		z_autoquality.value ? "on" : "off", z_targetfps.value, z_last_fps);
	Con_Printf ("fogcull %s (dist %.0f), particles x%.2f, boom %d (shake %s)\n",
		Zero_FogCullActive () ? "on" : "off", z_fogcull_dist.value, z_particles.value,
		(int)z_boom.value, z_boom_shake.value ? "on" : "off");
}

void Zero_Init (void)
{
	Cvar_RegisterVariable (&z_lod);
	Cvar_RegisterVariable (&z_lod1_px);
	Cvar_RegisterVariable (&z_lod2_px);
	Cvar_RegisterVariable (&z_lod_cheap_px);
	Cvar_RegisterVariable (&z_lod_debug);
	Cvar_RegisterVariable (&z_lod_hyst);
	Cvar_RegisterVariable (&z_fogcull);
	Cvar_RegisterVariable (&z_fogcull_dist);
	Cvar_RegisterVariable (&z_fogcull_start);
	Cvar_RegisterVariable (&z_fogcull_color);
	Cvar_RegisterVariable (&z_quality);
	Cvar_SetCallback (&z_quality, Zero_Quality_f);
	Cvar_RegisterVariable (&z_autoquality);
	Cvar_RegisterVariable (&z_liquidalpha);
	Cvar_RegisterVariable (&z_shadow_dist);
	Cvar_RegisterVariable (&z_targetfps);
	Cvar_RegisterVariable (&z_particles);
	Cvar_RegisterVariable (&z_rendermode);
	Cvar_RegisterVariable (&z_addparticles);
	Cvar_RegisterVariable (&z_glow_dist);
	Cvar_RegisterVariable (&z_boom);
	Cvar_RegisterVariable (&z_boom_shake);
	Cvar_RegisterVariable (&z_showquality);
	Cvar_RegisterVariable (&z_ps1);
	Cvar_RegisterVariable (&z_ps1_res);
	Cvar_RegisterVariable (&z_ps1_depth);
	Cmd_AddCommand ("z_status", Zero_Status_f);
	Cmd_AddCommand ("z_bench", Zero_Bench_f);
	Zero_CaptureInit ();
	Zero_SkelInit ();
	R_Decals_Init ();
	ZeroLuaCL_Init ();
	Cmd_AddCommand ("z_benchstages", Zero_BenchStages_f);
	Cmd_AddCommand ("z_boomtest", CL_BoomTest_f);
}

/* ------------------------------------------------------------------ PS1 look */

/* uploads the Ps1 uniform (x on/off, yz snap grid in pixels, w colour levels)
   for the currently bound world/alias program */
/*
PS1 look without shaders (old GL, -noglsl): an approximation. The 3D view is rendered
small (about z_ps1_res lines), copied into a 15-bit texture and stretched back with
point sampling, and the driver is asked for cheap texture perspective. That gives the
chunky pixels and the colour banding; the vertex wobble and true affine warp of the
shader version need per-vertex work and are not reproduced.
*/
qboolean Zero_PS1Fixed (void)
{
	return z_ps1.value != 0 && !gl_glsl_alias_able;
}

/* divisor for the 3D view (R_SetupGL / R_ScaleView): r_scale, or more for the shaderless PS1 look */
int Zero_ViewScale (void)
{
	int	scale = CLAMP (1, (int)r_scale.value, 4);

	if (Zero_PS1Fixed ())
	{
		static qboolean	told;
		int	want = (int)(r_refdef.vrect.height / CLAMP (60.0f, z_ps1_res.value, 2160.0f) + 0.5f);
		if (want > scale)
			scale = want;
		scale = CLAMP (1, scale, 8);
		if (!told)
		{
			told = true;
			Con_Printf ("z_ps1: no shaders here, using the approximation (low resolution, 15-bit colour)\n");
		}
	}
	return scale;
}

/* texture format R_ScaleView copies the view into: 0 = the normal one */
int Zero_PS1FixedDepth (void)
{
	if (!Zero_PS1Fixed ())
		return 0;
	return z_ps1_depth.value <= 15 ? 4 : (z_ps1_depth.value <= 31 ? 5 : 0);
}

void Zero_SetPS1Uniform (int loc)
{
	float h, w, aspect;

	if (loc < 0)
		return;
	if (!z_ps1.value)
	{
		GL_Uniform4fFunc (loc, 0, 1, 1, 255);
		return;
	}
	aspect = r_refdef.vrect.height > 0 ? (float)r_refdef.vrect.width / r_refdef.vrect.height : 1.333f;
	h = CLAMP (60.0f, z_ps1_res.value, 2160.0f);
	w = h * aspect;
	GL_Uniform4fFunc (loc, 1, w, h, CLAMP (3.0f, z_ps1_depth.value, 255.0f));
}
