/* Zero Engine -- shared declarations (GPL v2 or later, see zero_quality.c) */
#ifndef ZERO_H
#define ZERO_H

#define ZERO_ENGINE_NAME	"Zero Engine"
#define ZERO_ENGINE_VERSION	"0.3.0-dev"
#define ZERO_DEFAULT_GAME	"qzero"	/* game folder used when no -game is given */

extern cvar_t z_fogcull, z_fogcull_dist, z_particles, z_quality, z_autoquality;
extern cvar_t z_lod, z_lod1_px, z_lod2_px, z_lod_cheap_px, z_lod_debug;
float Zero_LODThresholdScale (void);
void R_AliasLODStats (void);
extern cvar_t z_rendermode, z_addparticles, z_glow_dist;
extern cvar_t z_boom, z_boom_shake;

void		Zero_Init (void);
void		Zero_Frame (double frametime);
void		Zero_GuessTierFromRenderer (const char *renderer);
qboolean	Zero_FogCullActive (void);
float		Zero_FogCullDist (void);
float		Zero_FogCullStart (void);
void		Zero_FogCullColor (float *rgb);
qboolean	Zero_CullBoxDistance (const vec3_t mins, const vec3_t maxs);
qboolean	Zero_ParticleSkip (void);
void		Zero_SetPS1Uniform (int loc);
void		Zero_Bench_f (void);
void		CL_BoomTest_f (void);
void		V_ExplosionKick (const vec3_t org);
void		R_BoomExplosion (const vec3_t org, qboolean is_tar);

struct entity_s;
int		R_GetRenderMode (const struct entity_s *ent);
void		R_SetRenderMode (int mode);

#endif
