/*
Copyright (C) 2026 Quake Zero project

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

snd_zero_dsp.c -- GoldSrc-style room acoustics (DSP) and underwater lowpass
Clean-room implementation for Zero Engine (Task M). No Half-Life SDK code used.
*/

#include "quakedef.h"

/* =========================================================================
 * Cvars & Public Interface
 * ========================================================================= */

cvar_t	z_dsp       = {"z_dsp", "2", CVAR_ARCHIVE};
cvar_t	z_dsp_debug = {"z_dsp_debug", "0", CVAR_NONE};

void S_ZeroDSP_Init (void);
void S_ZeroDSP_Reset (void);
void S_ZeroDSP_UpdateEnv (const vec3_t listener_pos, double frametime);
void S_ZeroDSP_Process (portable_samplepair_t *pb, int count);
void S_ZeroDSP_PrintInfo (void);

/* =========================================================================
 * Room Presets & Acoustic Parameters
 * ========================================================================= */

typedef enum
{
	ZDSP_PRESET_SMALL_ROOM = 0,
	ZDSP_PRESET_CORRIDOR   = 1,
	ZDSP_PRESET_LARGE_HALL = 2,
	ZDSP_PRESET_OUTDOORS   = 3,
	ZDSP_PRESET_COUNT      = 4
} zdsp_preset_id_t;

typedef struct
{
	const char	*id_name;
	const char	*tr_name;
	float		dry;
	float		wet;
	float		feedback;
	float		damping;
	float		ap_gain;
	float		comb_weights[4];
} zdsp_preset_t;

/*
 * Four room presets tuned for GoldSrc-like environmental character:
 * - Comb 0..1 are short delay taps (~14.9 ms, ~21.1 ms)
 * - Comb 2..3 are longer delay taps (~29.9 ms, ~39.7 ms)
 * Smoothly interpolating comb_weights[0..3], feedback, damping, ap_gain, dry,
 * and wet transitions between room geometries with zero delay-line clicks.
 */
static const zdsp_preset_t zdsp_presets[ZDSP_PRESET_COUNT] =
{
	/* 0: small_room (küçük oda) — tight early reflections, fast decay */
	{
		"small_room", "kucuk_oda",
		0.96f, 0.20f, 0.50f, 0.38f, 0.50f,
		{ 0.45f, 0.35f, 0.12f, 0.08f }
	},
	/* 1: corridor (koridor) — metallic flutter/tunnel tail, medium decay */
	{
		"corridor", "koridor",
		0.94f, 0.26f, 0.66f, 0.26f, 0.55f,
		{ 0.22f, 0.38f, 0.28f, 0.12f }
	},
	/* 2: large_hall (büyük salon) — spacious reverberant tail, warm HF damping */
	{
		"large_hall", "buyuk_salon",
		0.92f, 0.32f, 0.78f, 0.48f, 0.60f,
		{ 0.10f, 0.20f, 0.35f, 0.35f }
	},
	/* 3: outdoors (dış mekan) — open air, minimal distant reflection */
	{
		"outdoors", "dis_mekan",
		0.99f, 0.06f, 0.40f, 0.58f, 0.45f,
		{ 0.08f, 0.14f, 0.34f, 0.44f }
	}
};

/* =========================================================================
 * Comb + Allpass Reverb & Underwater Filter State
 * ========================================================================= */

#define ZDSP_NUM_COMBS		4
#define ZDSP_NUM_ALLPASS	2
#define ZDSP_MAX_COMB_SAMPLES	4096	/* supports up to 96 kHz sample rate */
#define ZDSP_MAX_AP_SAMPLES	1024

/* Reference delay lengths at 44100 Hz (mutually prime to avoid metallic periodicity) */
static const int zdsp_ref_comb_delays[ZDSP_NUM_COMBS]    = { 657, 931, 1319, 1751 };
static const int zdsp_ref_ap_delays[ZDSP_NUM_ALLPASS]    = { 221, 75 };
static const int zdsp_stereo_spread_comb                 = 23;
static const int zdsp_stereo_spread_ap                   = 11;

typedef struct
{
	/* Delay buffers for Left (0) and Right (1) channels */
	float		comb_buf[2][ZDSP_NUM_COMBS][ZDSP_MAX_COMB_SAMPLES];
	float		comb_store[2][ZDSP_NUM_COMBS];
	int		comb_idx[2][ZDSP_NUM_COMBS];
	int		comb_len[2][ZDSP_NUM_COMBS];

	float		ap_buf[2][ZDSP_NUM_ALLPASS][ZDSP_MAX_AP_SAMPLES];
	int		ap_idx[2][ZDSP_NUM_ALLPASS];
	int		ap_len[2][ZDSP_NUM_ALLPASS];

	/* 2-pole cascaded one-pole lowpass state for underwater muffling */
	float		uw_lp1[2];
	float		uw_lp2[2];
	float		uw_alpha;

	int		configured_speed;

	/* Target vs. smoothed continuous acoustic parameters */
	int		current_preset;
	qboolean	underwater;
	float		cur_dry;
	float		cur_wet;
	float		cur_feedback;
	float		cur_damping;
	float		cur_ap_gain;
	float		cur_comb_weights[ZDSP_NUM_COMBS];
	float		cur_uw_mix;

	/* Raycast environment cache & throttling */
	double		next_probe_time;
	vec3_t		last_probe_pos;
	struct qmodel_s	*last_worldmodel;
	int		last_mapserial;	/* host_mapserial: the pointer alone can repeat across maps */
	float		last_horiz_avg;
	float		last_horiz_aspect;
	float		last_up_dist;
	float		last_sky_ratio;

	/* CPU cost telemetry */
	double		last_mix_ms;
	double		avg_mix_ms;
	double		avg_us_per_1k;
	double		avg_cpu_pct;
	int		last_mix_samples;
	qboolean	last_debug;
} zdsp_state_t;

static zdsp_state_t zdsp;

/* =========================================================================
 * Delay Line Configuration for Sample Rate
 * ========================================================================= */

static void S_ZeroDSP_ConfigureRate (int speed)
{
	int	ch, i, len;
	float	scale, fc;

	if (speed <= 0)
		speed = 44100;
	if (zdsp.configured_speed == speed)
		return;

	zdsp.configured_speed = speed;
	scale = (float) speed / 44100.0f;

	for (ch = 0; ch < 2; ch++)
	{
		int spread_c = (ch == 1) ? (int)(zdsp_stereo_spread_comb * scale + 0.5f) : 0;
		int spread_a = (ch == 1) ? (int)(zdsp_stereo_spread_ap * scale + 0.5f) : 0;

		for (i = 0; i < ZDSP_NUM_COMBS; i++)
		{
			len = (int)(zdsp_ref_comb_delays[i] * scale + 0.5f) + spread_c;
			len = CLAMP (16, len, ZDSP_MAX_COMB_SAMPLES - 1);
			zdsp.comb_len[ch][i] = len;
			zdsp.comb_idx[ch][i] = 0;
			zdsp.comb_store[ch][i] = 0.0f;
		}
		for (i = 0; i < ZDSP_NUM_ALLPASS; i++)
		{
			len = (int)(zdsp_ref_ap_delays[i] * scale + 0.5f) + spread_a;
			len = CLAMP (8, len, ZDSP_MAX_AP_SAMPLES - 1);
			zdsp.ap_len[ch][i] = len;
			zdsp.ap_idx[ch][i] = 0;
		}
	}

	/* Underwater cutoff around 650 Hz: alpha = 1 - exp(-2*pi*fc / fs) */
	fc = 650.0f;
	zdsp.uw_alpha = 1.0f - expf (-2.0f * (float)M_PI * fc / (float)speed);
	zdsp.uw_alpha = CLAMP (0.02f, zdsp.uw_alpha, 0.95f);
}

/* =========================================================================
 * Cheap BSP Raycasting & Room Size / Openness Estimator
 * ========================================================================= */

/*
 * Checks if a segment [start..end] intersects a sky surface (SURF_DRAWSKY)
 * in the BSP render tree before hitting regular solid geometry.
 */
static int S_DSP_RayHitSkyNode (mnode_t *node, const vec3_t start, const vec3_t end, qboolean *hit_sky)
{
	float		front, back, frac;
	vec3_t		mid;
	mplane_t	*plane;

loc_loop:
	if (!node || node->contents < 0)
	{
		if (node && ((mleaf_t *)node)->contents == CONTENTS_SKY)
		{
			*hit_sky = true;
			return true;
		}
		return false;
	}

	plane = node->plane;
	if (plane->type < 3)
	{
		front = start[plane->type] - plane->dist;
		back  = end[plane->type]   - plane->dist;
	}
	else
	{
		front = DotProduct (start, plane->normal) - plane->dist;
		back  = DotProduct (end,   plane->normal) - plane->dist;
	}

	if ((back < 0) == (front < 0))
	{
		node = node->children[front < 0];
		goto loc_loop;
	}

	frac = front / (front - back);
	mid[0] = start[0] + (end[0] - start[0]) * frac;
	mid[1] = start[1] + (end[1] - start[1]) * frac;
	mid[2] = start[2] + (end[2] - start[2]) * frac;

	if (S_DSP_RayHitSkyNode (node->children[front < 0], start, mid, hit_sky))
		return true;

	if (cl.worldmodel && cl.worldmodel->surfaces)
	{
		unsigned int	i;
		msurface_t	*surf = cl.worldmodel->surfaces + node->firstsurface;
		for (i = 0; i < node->numsurfaces; i++, surf++)
		{
			int ds, dt;
			if (!surf->texinfo)
				continue;
			ds = (int)((double)DoublePrecisionDotProduct (mid, surf->texinfo->vecs[0]) + surf->texinfo->vecs[0][3]);
			dt = (int)((double)DoublePrecisionDotProduct (mid, surf->texinfo->vecs[1]) + surf->texinfo->vecs[1][3]);
			if (ds < surf->texturemins[0] || dt < surf->texturemins[1])
				continue;
			if (ds - surf->texturemins[0] > surf->extents[0] ||
			    dt - surf->texturemins[1] > surf->extents[1])
				continue;
			if (surf->flags & SURF_DRAWSKY)
				*hit_sky = true;
			return true;
		}
	}

	return S_DSP_RayHitSkyNode (node->children[front >= 0], mid, end, hit_sky);
}

/*
 * Casts a single ray from origin along unit dir up to max_dist using world hull 0.
 * Returns hit distance in Quake units and sets *out_sky if the ray hit sky.
 */
static float S_DSP_CastRay (const vec3_t origin, const vec3_t dir, float max_dist, qboolean *out_sky)
{
	vec3_t	end;
	trace_t	tr;
	float	dist;

	if (out_sky)
		*out_sky = false;

	if (!cl.worldmodel)
		return max_dist;

	end[0] = origin[0] + max_dist * dir[0];
	end[1] = origin[1] + max_dist * dir[1];
	end[2] = origin[2] + max_dist * dir[2];
	memset (&tr, 0, sizeof (tr));
	tr.fraction = 1.0f;
	tr.allsolid = true;
	VectorCopy (end, tr.endpos);

	SV_RecursiveHullCheck (&cl.worldmodel->hulls[0], 0, 0.0f, 1.0f, (float *)origin, end, &tr);
	dist = tr.fraction * max_dist;

	if (out_sky && dir[2] > 0.1f)
	{
		qboolean sky = false;
		if (cl.worldmodel->nodes)
			S_DSP_RayHitSkyNode (cl.worldmodel->nodes, origin, end, &sky);
		if (!sky)
		{
			mleaf_t *end_leaf = Mod_PointInLeaf (tr.endpos, cl.worldmodel);
			if (end_leaf && end_leaf->contents == CONTENTS_SKY)
				sky = true;
		}
		*out_sky = sky;
	}

	return dist;
}

/*
 * Selects a room preset (small_room, corridor, large_hall, outdoors) and underwater
 * state by casting a small set of cheap rays around the listener.
 *   - z_dsp 1: 6 cardinal rays (+X, -X, +Y, -Y, +Z, -Z)
 *   - z_dsp 2: 10 rays (6 cardinal + 4 upper diagonals for sky/hall openness)
 */
static int S_DSP_EstimateRoomPreset (const vec3_t origin, int quality_tier, qboolean *out_underwater)
{
	static const vec3_t dirs[10] =
	{
		{  1.0f,  0.0f,  0.0f },	/* 0: +X (East)  */
		{ -1.0f,  0.0f,  0.0f },	/* 1: -X (West)  */
		{  0.0f,  1.0f,  0.0f },	/* 2: +Y (North) */
		{  0.0f, -1.0f,  0.0f },	/* 3: -Y (South) */
		{  0.0f,  0.0f,  1.0f },	/* 4: +Z (Up)    */
		{  0.0f,  0.0f, -1.0f },	/* 5: -Z (Down)  */
		{  0.57735f,  0.57735f, 0.57735f },	/* 6: Up-NE */
		{ -0.57735f,  0.57735f, 0.57735f },	/* 7: Up-NW */
		{  0.57735f, -0.57735f, 0.57735f },	/* 8: Up-SE */
		{ -0.57735f, -0.57735f, 0.57735f }	/* 9: Up-SW */
	};
	mleaf_t		*leaf;
	float		d[10];
	qboolean	sky_hit;
	int		i, num_rays, sky_count = 0, upper_rays = 0;
	float		span_x, span_y, min_span, max_span, horiz_avg, aspect, up_dist, sky_ratio;
	int		ambient_sky = 0;

	*out_underwater = false;
	if (!cl.worldmodel || cls.state != ca_connected)
		return ZDSP_PRESET_SMALL_ROOM;

	leaf = Mod_PointInLeaf ((float *)origin, cl.worldmodel);
	if (leaf)
	{
		if (leaf->contents == CONTENTS_WATER ||
		    leaf->contents == CONTENTS_SLIME ||
		    leaf->contents == CONTENTS_LAVA)
		{
			*out_underwater = true;
		}
		ambient_sky = leaf->ambient_sound_level[AMBIENT_SKY];
	}

	num_rays = (quality_tier >= 2) ? 10 : 6;
	for (i = 0; i < num_rays; i++)
	{
		float max_d = (i == 5) ? 1024.0f : 2048.0f;
		sky_hit = false;
		d[i] = S_DSP_CastRay (origin, dirs[i], max_d, &sky_hit);
		if (dirs[i][2] > 0.1f)
		{
			upper_rays++;
			if (sky_hit || d[i] >= 1950.0f)
				sky_count++;
		}
	}

	span_x = d[0] + d[1];
	span_y = d[2] + d[3];
	min_span = q_min (span_x, span_y);
	max_span = q_max (span_x, span_y);
	horiz_avg = 0.25f * (d[0] + d[1] + d[2] + d[3]);
	aspect = (min_span > 16.0f) ? (max_span / min_span) : 10.0f;

	if (num_rays > 6)
		up_dist = 0.2f * (d[4] + d[6] + d[7] + d[8] + d[9]);
	else
		up_dist = d[4];

	sky_ratio = (upper_rays > 0) ? ((float)sky_count / (float)upper_rays) : 0.0f;

	zdsp.last_horiz_avg    = horiz_avg;
	zdsp.last_horiz_aspect = aspect;
	zdsp.last_up_dist      = up_dist;
	zdsp.last_sky_ratio    = sky_ratio;

	/* 1. Outdoors: upper rays hit sky or open courtyard with high ceiling */
	if (sky_ratio >= 0.40f || (ambient_sky > 128 && up_dist > 384.0f) ||
	    (up_dist > 900.0f && horiz_avg > 700.0f))
	{
		return ZDSP_PRESET_OUTDOORS;
	}

	/* 2. Corridor: elongated horizontal ratio with constrained width */
	if (aspect >= 2.25f && min_span < 340.0f && max_span >= 280.0f && up_dist < 420.0f)
	{
		return ZDSP_PRESET_CORRIDOR;
	}

	/* 3. Large Hall: large horizontal radius or tall vaulted ceiling */
	if (horiz_avg >= 270.0f || up_dist >= 320.0f || (min_span >= 420.0f && max_span >= 520.0f))
	{
		return ZDSP_PRESET_LARGE_HALL;
	}

	/* 4. Default indoor enclosed space: Small Room */
	return ZDSP_PRESET_SMALL_ROOM;
}

/* =========================================================================
 * Environment Update & Smooth Parameter Transitions
 * ========================================================================= */

void S_ZeroDSP_UpdateEnv (const vec3_t listener_pos, double frametime)
{
	int			tier, prev_preset, i;
	qboolean		prev_uw;
	vec3_t			move_delta;
	float			move_dist, rate, dt;
	const zdsp_preset_t	*target;
	float			target_dry, target_wet, target_fb, target_damp, target_ap, target_uw;

	tier = (int) z_dsp.value;
	if (tier <= 0)
		return;
	/* no world yet (connecting, changing map, or the first messages still on the
	   way with a long ping): nothing to measure the room against */
	if (!cl.worldmodel || !cl.worldmodel->nodes || cls.state != ca_connected || cls.signon < SIGNONS)
		return;

	if (cl.worldmodel != zdsp.last_worldmodel || host_mapserial != zdsp.last_mapserial)
	{
		S_ZeroDSP_Reset ();
		zdsp.last_worldmodel = cl.worldmodel;
		zdsp.last_mapserial = host_mapserial;
	}

	VectorSubtract (listener_pos, zdsp.last_probe_pos, move_delta);
	move_dist = VectorLength (move_delta);
	double probe_interval = (tier >= 2) ? 0.10 : 0.22;

	qboolean debug_on = (z_dsp_debug.value != 0.0f);
	qboolean force_debug_print = (debug_on && !zdsp.last_debug);
	zdsp.last_debug = debug_on;

	if (realtime >= zdsp.next_probe_time || move_dist > 24.0f || zdsp.next_probe_time == 0.0 || force_debug_print)
	{
		prev_preset = zdsp.current_preset;
		prev_uw     = zdsp.underwater;

		{
			/* Zero (Claude review): hysteresis -- a new room type must be measured on two
			   probes in a row before it is used, so standing on a corridor/hall border does
			   not flip the reverb back and forth; a listener inside solid (noclip) keeps
			   the last room */
			static int	pending = -1;
			static double	last_switch;
			mleaf_t		*lf = Mod_PointInLeaf ((float *)listener_pos, cl.worldmodel);
			int		cand;
			qboolean	uw = zdsp.underwater;
			if (!lf || lf->contents == CONTENTS_SOLID)
				cand = zdsp.current_preset;
			else
				cand = S_DSP_EstimateRoomPreset (listener_pos, tier, &uw);
			zdsp.underwater = uw;
			if (zdsp.current_preset < 0)
			{
				zdsp.current_preset = cand;
				last_switch = realtime;
			}
			if (cand == zdsp.current_preset)
				pending = -1;
			else if (cand == pending && realtime - last_switch > 1.0)	/* and at most one switch per second */
			{
				zdsp.current_preset = cand;
				pending = -1;
				last_switch = realtime;
			}
			else
				pending = cand;
		}
		VectorCopy (listener_pos, zdsp.last_probe_pos);
		zdsp.next_probe_time = realtime + probe_interval;

		if (debug_on && (force_debug_print || zdsp.current_preset != prev_preset || zdsp.underwater != prev_uw))
		{
			const zdsp_preset_t *p = &zdsp_presets[CLAMP (0, zdsp.current_preset, ZDSP_PRESET_COUNT - 1)];
			Con_Printf ("DSP: %s (%s)%s | horiz=%.0f aspect=%.1f up=%.0f sky=%.0f%% | mix=%.3f ms (%.1f us/1k)\n",
				    p->id_name, p->tr_name,
				    zdsp.underwater ? " [UNDERWATER LPF]" : "",
				    zdsp.last_horiz_avg, zdsp.last_horiz_aspect,
				    zdsp.last_up_dist, zdsp.last_sky_ratio * 100.0f,
				    zdsp.avg_mix_ms, zdsp.avg_us_per_1k);
		}
	}

	/* Smoothly interpolate active DSP parameters toward the target preset (tau ~ 0.30s) */
	dt = (frametime > 0.0 && frametime < 0.5) ? (float)frametime : 0.016f;
	rate = 1.0f - expf (-dt / 0.30f);
	rate = CLAMP (0.01f, rate, 1.0f);

	target = &zdsp_presets[CLAMP (0, zdsp.current_preset, ZDSP_PRESET_COUNT - 1)];
	target_dry  = target->dry;
	target_wet  = target->wet;
	target_fb   = target->feedback;
	target_damp = target->damping;
	target_ap   = target->ap_gain;
	target_uw   = zdsp.underwater ? 1.0f : 0.0f;

	if (zdsp.underwater)
	{
		/* Underwater increases damping and adds muffled resonant tail */
		target_wet  = 0.24f;
		target_fb   = 0.65f;
		target_damp = 0.75f;
	}

	zdsp.cur_dry      += rate * (target_dry  - zdsp.cur_dry);
	zdsp.cur_wet      += rate * (target_wet  - zdsp.cur_wet);
	zdsp.cur_feedback += rate * (target_fb   - zdsp.cur_feedback);
	zdsp.cur_damping  += rate * (target_damp - zdsp.cur_damping);
	zdsp.cur_ap_gain  += rate * (target_ap   - zdsp.cur_ap_gain);
	zdsp.cur_uw_mix   += rate * (target_uw   - zdsp.cur_uw_mix);

	for (i = 0; i < ZDSP_NUM_COMBS; i++)
		zdsp.cur_comb_weights[i] += rate * (target->comb_weights[i] - zdsp.cur_comb_weights[i]);
}

/* =========================================================================
 * Single-Pass Mixer Processing (Comb + Allpass Reverb & Underwater LPF)
 * ========================================================================= */

void S_ZeroDSP_Process (portable_samplepair_t *pb, int count)
{
	int	tier, i, k;
	double	t0, t1, elapsed_ms, audio_ms, pct, us_per_1k;
	float	dry, wet, fb, damp, damp_inv, ap_g, uw_mix, uw_a;
	float	w0, w1, w2, w3;
	float	lp1_l, lp2_l, lp1_r, lp2_r;

	tier = (int) z_dsp.value;
	if (tier <= 0 || count <= 0 || !pb)
		return;

	S_ZeroDSP_ConfigureRate (shm ? shm->speed : 44100);

	t0 = Sys_DoubleTime ();

	dry      = zdsp.cur_dry;
	wet      = zdsp.cur_wet;
	fb       = CLAMP (0.0f, zdsp.cur_feedback, 0.92f);
	damp     = CLAMP (0.0f, zdsp.cur_damping,  0.95f);
	damp_inv = 1.0f - damp;
	ap_g     = CLAMP (0.0f, zdsp.cur_ap_gain,  0.75f);
	uw_mix   = CLAMP (0.0f, zdsp.cur_uw_mix,   1.0f);
	uw_a     = zdsp.uw_alpha;

	w0 = zdsp.cur_comb_weights[0];
	w1 = zdsp.cur_comb_weights[1];
	w2 = zdsp.cur_comb_weights[2];
	w3 = zdsp.cur_comb_weights[3];

	lp1_l = zdsp.uw_lp1[0];
	lp2_l = zdsp.uw_lp2[0];
	lp1_r = zdsp.uw_lp1[1];
	lp2_r = zdsp.uw_lp2[1];

	if (tier >= 2)
	{
		/* Tier 2 (Full Quality): 4 parallel lowpass-feedback combs + 2 cascaded Schroeder allpasses */
		for (i = 0; i < count; i++)
		{
			float in_l = (float) pb[i].left;
			float in_r = (float) pb[i].right;
			/* Tiny anti-denormal bias (<< 1 LSB in 24-bit fixed-point scale) */
			float exc_l = in_l + 1e-6f;
			float exc_r = in_r - 1e-6f;
			float sum_l = 0.0f, sum_r = 0.0f;
			float cw[4] = { w0, w1, w2, w3 };

			for (k = 0; k < ZDSP_NUM_COMBS; k++)
			{
				int   idx_l = zdsp.comb_idx[0][k];
				int   idx_r = zdsp.comb_idx[1][k];
				float del_l = zdsp.comb_buf[0][k][idx_l];
				float del_r = zdsp.comb_buf[1][k][idx_r];
				float st_l  = del_l * damp_inv + zdsp.comb_store[0][k] * damp;
				float st_r  = del_r * damp_inv + zdsp.comb_store[1][k] * damp;

				zdsp.comb_store[0][k] = st_l;
				zdsp.comb_store[1][k] = st_r;
				zdsp.comb_buf[0][k][idx_l] = exc_l + st_l * fb;
				zdsp.comb_buf[1][k][idx_r] = exc_r + st_r * fb;

				if (++idx_l >= zdsp.comb_len[0][k]) idx_l = 0;
				if (++idx_r >= zdsp.comb_len[1][k]) idx_r = 0;
				zdsp.comb_idx[0][k] = idx_l;
				zdsp.comb_idx[1][k] = idx_r;

				sum_l += del_l * cw[k];
				sum_r += del_r * cw[k];
			}

			for (k = 0; k < ZDSP_NUM_ALLPASS; k++)
			{
				int   aidx_l = zdsp.ap_idx[0][k];
				int   aidx_r = zdsp.ap_idx[1][k];
				float bout_l = zdsp.ap_buf[0][k][aidx_l];
				float bout_r = zdsp.ap_buf[1][k][aidx_r];
				float nout_l = -sum_l + bout_l;
				float nout_r = -sum_r + bout_r;

				zdsp.ap_buf[0][k][aidx_l] = sum_l + bout_l * ap_g;
				zdsp.ap_buf[1][k][aidx_r] = sum_r + bout_r * ap_g;
				if (++aidx_l >= zdsp.ap_len[0][k]) aidx_l = 0;
				if (++aidx_r >= zdsp.ap_len[1][k]) aidx_r = 0;
				zdsp.ap_idx[0][k] = aidx_l;
				zdsp.ap_idx[1][k] = aidx_r;

				sum_l = nout_l;
				sum_r = nout_r;
			}

			/* Stereo cross-mix of diffuse reverb tail + dry signal */
			float out_l = in_l * dry + (sum_l * 0.85f + sum_r * 0.15f) * wet;
			float out_r = in_r * dry + (sum_r * 0.85f + sum_l * 0.15f) * wet;

			/* Underwater 2-pole lowpass filter */
			if (uw_mix > 0.001f)
			{
				lp1_l += uw_a * (out_l - lp1_l);
				lp2_l += uw_a * (lp1_l - lp2_l);
				lp1_r += uw_a * (out_r - lp1_r);
				lp2_r += uw_a * (lp1_r - lp2_r);
				out_l = out_l * (1.0f - uw_mix) + lp2_l * uw_mix;
				out_r = out_r * (1.0f - uw_mix) + lp2_r * uw_mix;
			}

			pb[i].left  = (int) CLAMP (-32768.0f * 256.0f, out_l, 32767.0f * 256.0f);
			pb[i].right = (int) CLAMP (-32768.0f * 256.0f, out_r, 32767.0f * 256.0f);
		}
	}
	else
	{
		/* Tier 1 (Economical Quality): 2 combs (short + long) + 1 allpass + underwater LPF */
		float w_short = w0 + w1;
		float w_long  = w2 + w3;

		for (i = 0; i < count; i++)
		{
			float in_l  = (float) pb[i].left;
			float in_r  = (float) pb[i].right;
			float exc_l = in_l + 1e-6f;
			float exc_r = in_r - 1e-6f;
			float sum_l, sum_r;

			/* Comb 1 (short/medium) */
			{
				int   idx_l = zdsp.comb_idx[0][1];
				int   idx_r = zdsp.comb_idx[1][1];
				float del_l = zdsp.comb_buf[0][1][idx_l];
				float del_r = zdsp.comb_buf[1][1][idx_r];
				float st_l  = del_l * damp_inv + zdsp.comb_store[0][1] * damp;
				float st_r  = del_r * damp_inv + zdsp.comb_store[1][1] * damp;

				zdsp.comb_store[0][1] = st_l;
				zdsp.comb_store[1][1] = st_r;
				zdsp.comb_buf[0][1][idx_l] = exc_l + st_l * fb;
				zdsp.comb_buf[1][1][idx_r] = exc_r + st_r * fb;
				if (++idx_l >= zdsp.comb_len[0][1]) idx_l = 0;
				if (++idx_r >= zdsp.comb_len[1][1]) idx_r = 0;
				zdsp.comb_idx[0][1] = idx_l;
				zdsp.comb_idx[1][1] = idx_r;
				sum_l = del_l * w_short;
				sum_r = del_r * w_short;
			}
			/* Comb 3 (long) */
			{
				int   idx_l = zdsp.comb_idx[0][3];
				int   idx_r = zdsp.comb_idx[1][3];
				float del_l = zdsp.comb_buf[0][3][idx_l];
				float del_r = zdsp.comb_buf[1][3][idx_r];
				float st_l  = del_l * damp_inv + zdsp.comb_store[0][3] * damp;
				float st_r  = del_r * damp_inv + zdsp.comb_store[1][3] * damp;

				zdsp.comb_store[0][3] = st_l;
				zdsp.comb_store[1][3] = st_r;
				zdsp.comb_buf[0][3][idx_l] = exc_l + st_l * fb;
				zdsp.comb_buf[1][3][idx_r] = exc_r + st_r * fb;
				if (++idx_l >= zdsp.comb_len[0][3]) idx_l = 0;
				if (++idx_r >= zdsp.comb_len[1][3]) idx_r = 0;
				zdsp.comb_idx[0][3] = idx_l;
				zdsp.comb_idx[1][3] = idx_r;
				sum_l += del_l * w_long;
				sum_r += del_r * w_long;
			}
			/* Allpass 0 */
			{
				int   aidx_l = zdsp.ap_idx[0][0];
				int   aidx_r = zdsp.ap_idx[1][0];
				float bout_l = zdsp.ap_buf[0][0][aidx_l];
				float bout_r = zdsp.ap_buf[1][0][aidx_r];
				float nout_l = -sum_l + bout_l;
				float nout_r = -sum_r + bout_r;

				zdsp.ap_buf[0][0][aidx_l] = sum_l + bout_l * ap_g;
				zdsp.ap_buf[1][0][aidx_r] = sum_r + bout_r * ap_g;
				if (++aidx_l >= zdsp.ap_len[0][0]) aidx_l = 0;
				if (++aidx_r >= zdsp.ap_len[1][0]) aidx_r = 0;
				zdsp.ap_idx[0][0] = aidx_l;
				zdsp.ap_idx[1][0] = aidx_r;
				sum_l = nout_l;
				sum_r = nout_r;
			}

			float out_l = in_l * dry + (sum_l * 0.85f + sum_r * 0.15f) * wet;
			float out_r = in_r * dry + (sum_r * 0.85f + sum_l * 0.15f) * wet;

			if (uw_mix > 0.001f)
			{
				lp1_l += uw_a * (out_l - lp1_l);
				lp2_l += uw_a * (lp1_l - lp2_l);
				lp1_r += uw_a * (out_r - lp1_r);
				lp2_r += uw_a * (lp1_r - lp2_r);
				out_l = out_l * (1.0f - uw_mix) + lp2_l * uw_mix;
				out_r = out_r * (1.0f - uw_mix) + lp2_r * uw_mix;
			}

			pb[i].left  = (int) CLAMP (-32768.0f * 256.0f, out_l, 32767.0f * 256.0f);
			pb[i].right = (int) CLAMP (-32768.0f * 256.0f, out_r, 32767.0f * 256.0f);
		}
	}

	zdsp.uw_lp1[0] = lp1_l;
	zdsp.uw_lp2[0] = lp2_l;
	zdsp.uw_lp1[1] = lp1_r;
	zdsp.uw_lp2[1] = lp2_r;

	t1 = Sys_DoubleTime ();
	elapsed_ms = (t1 - t0) * 1000.0;
	audio_ms   = ((double) count * 1000.0) / (double) zdsp.configured_speed;
	pct        = (audio_ms > 0.0) ? (elapsed_ms / audio_ms * 100.0) : 0.0;
	us_per_1k  = (elapsed_ms * 1000.0 * 1024.0) / (double) count;

	zdsp.last_mix_ms      = elapsed_ms;
	zdsp.last_mix_samples = count;
	if (zdsp.avg_mix_ms == 0.0)
	{
		zdsp.avg_mix_ms    = elapsed_ms;
		zdsp.avg_us_per_1k = us_per_1k;
		zdsp.avg_cpu_pct   = pct;
	}
	else
	{
		zdsp.avg_mix_ms    = zdsp.avg_mix_ms    * 0.90 + elapsed_ms * 0.10;
		zdsp.avg_us_per_1k = zdsp.avg_us_per_1k * 0.90 + us_per_1k  * 0.10;
		zdsp.avg_cpu_pct   = zdsp.avg_cpu_pct   * 0.90 + pct        * 0.10;
	}
}

/* =========================================================================
 * Initialization, Reset & Diagnostics
 * ========================================================================= */

void S_ZeroDSP_Reset (void)
{
	int			i;
	const zdsp_preset_t	*p = &zdsp_presets[ZDSP_PRESET_SMALL_ROOM];

	memset (zdsp.comb_buf,   0, sizeof (zdsp.comb_buf));
	memset (zdsp.comb_store, 0, sizeof (zdsp.comb_store));
	memset (zdsp.comb_idx,   0, sizeof (zdsp.comb_idx));
	memset (zdsp.ap_buf,     0, sizeof (zdsp.ap_buf));
	memset (zdsp.ap_idx,     0, sizeof (zdsp.ap_idx));
	memset (zdsp.uw_lp1,     0, sizeof (zdsp.uw_lp1));
	memset (zdsp.uw_lp2,     0, sizeof (zdsp.uw_lp2));

	zdsp.current_preset = -1;
	zdsp.underwater     = false;
	zdsp.last_debug     = false;
	zdsp.cur_dry        = p->dry;
	zdsp.cur_wet        = p->wet;
	zdsp.cur_feedback   = p->feedback;
	zdsp.cur_damping    = p->damping;
	zdsp.cur_ap_gain    = p->ap_gain;
	zdsp.cur_uw_mix     = 0.0f;
	for (i = 0; i < ZDSP_NUM_COMBS; i++)
		zdsp.cur_comb_weights[i] = p->comb_weights[i];
	zdsp.next_probe_time = 0.0;
}

void S_ZeroDSP_PrintInfo (void)
{
	const zdsp_preset_t *p = &zdsp_presets[CLAMP (0, zdsp.current_preset, ZDSP_PRESET_COUNT - 1)];
	Con_Printf ("DSP (z_dsp=%d): preset=%s (%s)%s, wet=%.2f, fb=%.2f, damp=%.2f, uw_mix=%.2f\n",
		    (int)z_dsp.value, p->id_name, p->tr_name,
		    zdsp.underwater ? " + underwater_lpf" : "",
		    zdsp.cur_wet, zdsp.cur_feedback, zdsp.cur_damping, zdsp.cur_uw_mix);
	Con_Printf ("DSP geometry: horiz=%.0f u, aspect=%.2f, up=%.0f u, sky=%.0f%%\n",
		    zdsp.last_horiz_avg, zdsp.last_horiz_aspect,
		    zdsp.last_up_dist, zdsp.last_sky_ratio * 100.0f);
	Con_Printf ("DSP CPU cost: %.4f ms/mix (%d samples), %.2f us/1024 samples (%.3f%% of audio budget)\n",
		    zdsp.avg_mix_ms, zdsp.last_mix_samples,
		    zdsp.avg_us_per_1k, zdsp.avg_cpu_pct);
}

void S_ZeroDSP_Init (void)
{
	Cvar_RegisterVariable (&z_dsp);
	Cvar_RegisterVariable (&z_dsp_debug);
	Cmd_AddCommand ("z_dsp_info", S_ZeroDSP_PrintInfo);
	S_ZeroDSP_Reset ();
	S_ZeroDSP_ConfigureRate (shm ? shm->speed : 44100);
}
