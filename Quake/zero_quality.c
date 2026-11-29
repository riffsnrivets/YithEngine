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
  * z_quality       rung of the power scale, 0..4: 0 PS1 / Saturn class, 1 Nintendo 64,
                    2 PS2 / GameCube / Xbox, 3 the generation after, 4 current. Each rung
                    writes a small set of existing cvars, so everything stays tweakable,
                    and carries a content budget (see ztiers).
  * z_budget        compares the scene on screen with a rung's budget.
  * z_content       content rung: which cooked variants of the assets (rungN folders, see
                    common.c) a map is loaded with. -1 = the rung in use when the map starts
                    loading, 0..4 = that rung. Latched per map, never changes inside one.
  * z_lines         3D view height in lines the rung renders at (0 = native).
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
cvar_t	z_quality = {"z_quality", "4", CVAR_ARCHIVE};
cvar_t	z_content = {"z_content", "-1", CVAR_ARCHIVE};	/* content rung, -1 = follow the rung in use; read at map load only */
cvar_t	z_lines = {"z_lines", "0", CVAR_NONE};	/* 3D view rendered at about this many lines, 0 = native; set by the rung */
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
	static const float scales[5] = {2.0f, 1.5f, 1.25f, 1.0f, 1.0f};
	return scales[(int)CLAMP (0.0f, z_quality.value, 4.0f)];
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

/*
The power scale. A rung is a class of machine, named after the consoles of its time; it is a
measure of how heavy a scene may be, not a promise to run on that hardware. Budget numbers are
per frame / per item, 0 = no limit. z_budget prints a scene against them, and the data pipeline
is meant to cook content down to them.
*/
#define ZTIERS	5
typedef struct
{
	const char	*name;
	const char	*label;
	const char	*cmds;
	int		tris;		/* triangles on screen */
	int		model_tris;	/* one character or prop */
	int		bones;		/* one skeleton */
	int		tex;		/* longest side of a texture, pixels */
	float		tex_mb;		/* textures in view, megabytes */
	int		lines;		/* height of the 3D view */
} ztier_t;

static const ztier_t ztiers[ZTIERS] =
{
	{ "0 ps1", "PS1 / Saturn / old PC",
	  "z_fogcull 1; z_fogcull_dist 1100; z_particles 0.25; z_liquidalpha 0; r_scale 1; z_lines 240; r_dynamic 0; gl_flashblend 1; "
	  "r_shadows 0; r_lerpmodels 0; r_lerpmove 0; r_waterwarp 0; r_oldwater 1; r_particles 2; "
	  "gl_texturemode GL_NEAREST_MIPMAP_NEAREST; z_boom 0; z_dsp 1; z_skel_cheap 1; z_skel_animfps 15\n",
	  2500, 500, 20, 128, 1.0f, 240 },
	{ "1 n64", "Nintendo 64",
	  "z_liquidalpha 1; z_fogcull 1; z_fogcull_dist 1800; z_particles 0.5; r_scale 1; z_lines 240; r_dynamic 0; gl_flashblend 1; "
	  "r_shadows 0; r_lerpmodels 1; r_lerpmove 1; r_waterwarp 0; r_oldwater 1; r_particles 2; "
	  "gl_texturemode GL_NEAREST_MIPMAP_LINEAR; z_boom 1; z_dsp 1; z_skel_cheap 0; z_skel_animfps 0\n",
	  5000, 800, 24, 128, 2.0f, 240 },	/* the real machine took 64 pixels or less per texture tile */
	{ "2 ps2", "PS2 / GameCube / Xbox",
	  "z_liquidalpha 1; z_fogcull 0; z_particles 1; r_scale 1; z_lines 480; r_dynamic 1; gl_flashblend 0; r_shadows 0; "
	  "r_lerpmodels 1; r_lerpmove 1; r_waterwarp 1; r_oldwater 0; r_particles 1; "
	  "gl_texturemode GL_NEAREST_MIPMAP_LINEAR; z_boom 2; z_dsp 2; z_skel_cheap 0; z_skel_animfps 0\n",
	  50000, 4000, 64, 512, 16.0f, 480 },
	{ "3 hd", "PS3 / Xbox 360 class",
	  "z_liquidalpha 1; z_fogcull 0; z_particles 1; r_scale 1; z_lines 720; r_dynamic 1; gl_flashblend 0; r_shadows 1; "
	  "r_lerpmodels 1; r_lerpmove 1; r_waterwarp 1; r_oldwater 0; r_particles 1; "
	  "gl_texturemode GL_NEAREST_MIPMAP_LINEAR; z_boom 2; z_dsp 2; z_skel_cheap 0; z_skel_animfps 0\n",
	  500000, 15000, 128, 2048, 256.0f, 720 },
	{ "4 current", "current hardware",
	  "z_liquidalpha 1; z_fogcull 0; z_particles 1; r_scale 1; z_lines 0; r_dynamic 1; gl_flashblend 0; r_shadows 1; "
	  "r_lerpmodels 1; r_lerpmove 1; r_waterwarp 1; r_oldwater 0; r_particles 1; "
	  "gl_texturemode GL_NEAREST_MIPMAP_LINEAR; z_boom 2; z_dsp 2; z_skel_cheap 0; z_skel_animfps 0\n",
	  0, 0, 0, 0, 0, 0 },
};

/* ------------------------------------------------------------------ budget meter */

static double	zb_work_sum, zb_sv_sum, zb_sv_max;
static int	zb_work_n, zb_sv_n;
static float	zb_work_ms, zb_sv_ms, zb_sv_peak;	/* averages over the last 64 frames */

void Zero_ServerTime (double seconds)
{
	zb_sv_sum += seconds;
	if (seconds > zb_sv_max)
		zb_sv_max = seconds;
	if (++zb_sv_n >= 64)
	{
		zb_sv_ms = (float)(zb_sv_sum * 1000 / zb_sv_n);
		zb_sv_peak = (float)(zb_sv_max * 1000);
		zb_sv_sum = zb_sv_max = 0;
		zb_sv_n = 0;
	}
}

#define ZB_ROWS	5
static qboolean ZB_Fits (const ztier_t *t, const double *have)
{
	const double	lim[ZB_ROWS] = {t->tris, t->model_tris, t->bones, t->tex, t->tex_mb};
	int		i;
	for (i = 0; i < ZB_ROWS; i++)
		if (lim[i] > 0 && have[i] > lim[i])
			return false;
	return true;
}

static void ZB_Row (const char *what, double have, double limit, qboolean frac)
{
	char	lim[32];
	if (limit > 0)
		q_snprintf (lim, sizeof (lim), frac ? "%.1f" : "%.0f", limit);
	else
		q_strlcpy (lim, "-", sizeof (lim));
	Con_Printf (frac ? "%-44s %9.1f %9s  %s\n" : "%-44s %9.0f %9s  %s\n", what, have, lim,
		limit > 0 && have > limit ? "OVER" : "ok");
}

/* z_budget [rung]: the scene on screen against a rung's budget (default: the rung in use) */
static void Zero_Budget_f (void)
{
	const ztier_t	*t;
	const char	*texname, *modelname = "";
	char		label[96];
	double		have[ZB_ROWS];
	int		i, rung, maxside, texcount, model_tris = 0, bones = 0, fits;
	float		texmb;

	if (cls.state != ca_connected || !cl.worldmodel)
	{
		Con_Printf ("z_budget: load a map first\n");
		return;
	}
	rung = (Cmd_Argc () > 1) ? atoi (Cmd_Argv (1)) : q_max (0, z_tier_applied);
	rung = CLAMP (0, rung, ZTIERS - 1);
	t = &ztiers[rung];

	for (i = -1; i < cl_numvisedicts; i++)
	{
		entity_t	*e = (i < 0) ? &cl.viewent : cl_visedicts[i];
		qmodel_t	*m = e->model;
		int		tris = 0, nb = 0;
		if (!m)
			continue;
		if (m->type == mod_alias)
			tris = ((aliashdr_t *) Mod_Extradata (m))->numtris;
		else if (!Zero_SkelModelStats (m, &tris, &nb))
			continue;
		if (tris > model_tris)
		{
			model_tris = tris;
			modelname = m->name;
		}
		if (nb > bones)
			bones = nb;
	}
	Zero_TexFrameStats (&maxside, &texname, &texmb, &texcount);

	have[0] = rs_brushpolys * 2.0 + rs_aliaspolys;
	have[1] = model_tris;
	have[2] = bones;
	have[3] = maxside;
	have[4] = texmb;

	Con_Printf ("\nZero budget against rung %s (%s)\n", t->name, t->label);
	Con_Printf ("%-44s %9s %9s\n", "", "scene", "budget");
	q_snprintf (label, sizeof (label), "triangles (%d world polys x2 + %d model)", rs_brushpolys, rs_aliaspolys);
	ZB_Row (label, have[0], t->tris, false);
	q_snprintf (label, sizeof (label), "largest model: %.28s", modelname);
	ZB_Row (label, have[1], t->model_tris, false);
	ZB_Row ("bones in one skeleton", have[2], t->bones, false);
	q_snprintf (label, sizeof (label), "largest texture: %.26s", texname);
	ZB_Row (label, have[3], t->tex, false);
	q_snprintf (label, sizeof (label), "textures in view, MB (%d textures)", texcount);
	ZB_Row (label, have[4], t->tex_mb, true);

	for (fits = 0; fits < ZTIERS - 1; fits++)
		if (ZB_Fits (&ztiers[fits], have))
			break;
	Con_Printf ("this view fits rung %s (%s)\n", ztiers[fits].name, ztiers[fits].label);
	Con_Printf ("not counted: 3D view %d lines (rung renders at %s), engine data %.1f MB (PC formats)\n",
		r_refdef.vrect.height / Zero_ViewScale (), t->lines ? va ("%d", t->lines) : "native",
		Hunk_LowMark () / (1024.0 * 1024.0));
	Con_Printf ("this machine: frame work %.2f ms, game logic %.3f ms per server frame (worst %.2f)\n",
		zb_work_ms, zb_sv_ms, zb_sv_peak);
	Con_Printf ("content rung %d, %d files from rung folders\n", COM_ContentRung (), COM_RungFiles ());
}

/* ------------------------------------------------------------------ content rung */

/*
Host_ClearMemory: a new map starts loading and nothing of it is loaded yet. The content rung
is fixed here for the whole map; z_quality (or the adaptive tier) moving later does not touch
it. If it differs from the previous map's, everything cached under the old rung goes, the way
the "game" command does it (COM_Game_f): cached sounds and alias models (Cache_Flush), every
model entry with its textures (Mod_ResetAll, R_NewGame). Brush models, sprites and skeletal models were
already dropped by Mod_ClearAll, and sv / cl were zeroed just before.

Mod_ResetAll hands the model entries out again from the first one, so nothing on the client
may keep a model pointer across it. On a listen server CL_ClearState, which normally does
that clearing, only runs later, when the server info arrives; the part of it that concerns
model pointers is therefore done here first (see the comments below). Doing it early is safe:
all of it is state of the map that has just ended, CL_ClearState clears the same things again,
and nothing is drawn in between (cl.worldmodel is NULL, cls.signon is 0).
*/
void Zero_ContentLatch (void)
{
	int	rung = (int) z_content.value;

	if (rung < 0 || rung > COM_RUNG_PLAIN)	/* -1: the rung in use */
	{
		if (z_tier_applied >= 0)
			rung = z_tier_applied;
		else	/* "+map" on the command line: no frame has run yet. Take the tier the first
			   Zero_Frame is about to apply (same choice as there); nothing is applied here. */
			rung = (z_autoquality.value && z_guessed_tier >= 0) ? z_guessed_tier : (int) z_quality.value;
		rung = CLAMP (0, rung, ZTIERS - 1);
	}
	if (!COM_SetContentRung (rung))
		return;		/* same rung as the last map, or no rung folders anywhere */
	Con_DPrintf ("Zero: content rung %d, flushing cached models and sounds\n", rung);
	S_StopAllSounds (true);	/* channels must not keep playing samples that are about to go */
	R_Decals_Clear ();		/* decals hold entity pointers into the client state */
	Zero_SkelClearCache ();		/* per-entity pose / LOD / share caches, keyed by entity and model */
	Zero_SkelDropTestEnts ();	/* z_skeltest and z_skelbench entities: static, with model pointers */
	memset (cl_temp_entities, 0, sizeof(cl_temp_entities));	/* entity_t.model */
	memset (cl_beams, 0, sizeof(cl_beams));			/* beam_t.model */
	memset (cl_static_entities, 0, sizeof(cl_static_entities));	/* unused now: cl.num_statics is 0 */
	cl_numvisedicts = 0;		/* the list of entities to draw: pointers to all of the above */
	/* not touched: cl (model_precache, viewent: zeroed by Host_ClearMemory just before);
	   cl_entities, which is hunk memory of the old map that Hunk_FreeToLowMark has just
	   zeroed, so every model pointer in it is already NULL */
	Cache_Flush ();
	Mod_ResetAll ();
	R_NewGame ();		/* player skin pointers: their textures went with the models */
}

/* CL_ParseServerInfo, after the map's models and sounds are in */
void Zero_ContentReport (void)
{
	if (COM_ContentRung () < COM_RUNG_PLAIN && COM_RungFiles () > 0)
		Con_Printf ("Zero: content rung %d (rung folders in use)\n", COM_ContentRung ());
}

static void Zero_ApplyTier (int tier, qboolean announce)
{
	tier = CLAMP (0, tier, ZTIERS - 1);
	if (tier == z_tier_applied)
		return;
	z_tier_applied = tier;
	/* run the tier's settings next, not after everything already queued: appended to the end,
	   they waited behind the rest of a config file that used "wait" */
	Cbuf_InsertText (ztiers[tier].cmds);
	if (z_quality.value != tier)
		Cvar_SetValueQuick (&z_quality, tier);
	if (announce && z_last_fps > 0)
		Con_Printf ("Zero: quality tier %s, %s (%.0f fps measured)\n", ztiers[tier].name, ztiers[tier].label, z_last_fps);
	else if (announce)
		Con_Printf ("Zero: quality tier %s, %s\n", ztiers[tier].name, ztiers[tier].label);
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
	int tier = ZTIERS - 1;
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
		tier = 3;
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
	static int lastserial;		/* host_mapserial: the world pointer alone can repeat across maps */
	static double warmup_until;
	float fps, target;

	R_AliasLODStats ();
	if (frametime > 0 && frametime < 0.5)
	{
		zb_work_sum += frametime;
		if (++zb_work_n >= 64)
		{
			zb_work_ms = (float)(zb_work_sum * 1000 / zb_work_n);
			zb_work_sum = 0;
			zb_work_n = 0;
		}
	}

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
	if (cl.worldmodel != lastworld || host_mapserial != lastserial)		// new map: ignore loading hitches for 3 seconds
	{
		lastworld = cl.worldmodel;
		lastserial = host_mapserial;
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
	if (fps > target * 1.5f && z_tier_applied < ZTIERS - 1)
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
	Cvar_RegisterVariable (&z_content);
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
	Cvar_RegisterVariable (&z_lines);
	Cmd_AddCommand ("z_status", Zero_Status_f);
	Cmd_AddCommand ("z_budget", Zero_Budget_f);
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

	if (z_lines.value > 0)
	{	/* the rung's resolution: the largest whole divisor that keeps at least z_lines lines */
		int	want = (int)(r_refdef.vrect.height / q_max (120.0f, z_lines.value));
		if (want > scale)
			scale = CLAMP (1, want, 8);
	}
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
