/* Zero Engine -- shared declarations (GPL v2 or later, see zero_quality.c) */
#ifndef ZERO_H
#define ZERO_H

#define ZERO_ENGINE_NAME	"Yith Engine"
#define ZERO_ENGINE_VERSION	"1.0.0-rc"
#define ZERO_DEFAULT_GAME	"qzero"	/* game folder used when no -game is given */
#define ZERO_BASE_GAME	"zbase"	/* base data of a release; used instead of id1 where it exists */

extern cvar_t z_fogcull, z_fogcull_dist, z_particles, z_quality, z_autoquality, z_content;
extern cvar_t z_startmap;	/* zero_gameapi.c: map of "new game" and of a dedicated server without +map */
extern cvar_t z_lod, z_lod1_px, z_lod2_px, z_lod_cheap_px, z_lod_debug;
extern cvar_t z_lod_hyst;
float Zero_LODThresholdScale (void);
void R_AliasLODStats (void);
extern cvar_t z_rendermode, z_addparticles, z_glow_dist;
extern cvar_t z_boom, z_boom_shake;

void		Zero_Init (void);
void		Zero_PrintVersion (void);	/* zero_splash.c: -version, with the copyright lines */
void		Zero_SplashBegin (void);	/* zero_splash.c: the picture shown while the engine starts */
void		Zero_SplashEnd (void);
void		Zero_Frame (double frametime);
void		Zero_GuessTierFromRenderer (const char *renderer);
qboolean	Zero_FogCullActive (void);
float		Zero_FogCullDist (void);
float		Zero_FogCullStart (void);
void		Zero_FogCullColor (float *rgb);
qboolean	Zero_CullBoxDistance (const vec3_t mins, const vec3_t maxs);
qboolean	Zero_ParticleSkip (void);
void		Zero_SetPS1Uniform (int loc);
qboolean	Zero_PS1Fixed (void);		/* z_ps1 on a GL without shaders */
int		Zero_ViewScale (void);
int		Zero_PS1FixedDepth (void);
void		Zero_ServerTime (double seconds);	/* host.c: time of one server frame */
void		Zero_ContentLatch (void);	/* host.c: a map starts loading, latch the content rung */
void		Zero_ContentReport (void);	/* cl_parse.c: the map's models and sounds are loaded */
qboolean	Zero_SkelModelStats (qmodel_t *m, int *tris, int *bones);	/* r_skel.c */
void		Zero_TexFrameStats (int *maxside, const char **name, float *mb, int *count);	/* gl_texmgr.c */
void		Zero_Bench_f (void);
void		Zero_CaptureInit (void);	// zero_capture.c: z_capture, PNG frame sequences
void		Zero_CaptureFrame (void);	// end of every rendered frame, before the swap
extern cvar_t	host_framerate;
void		CL_BoomTest_f (void);
void		Zero_MergeStaticBrushModels (void);
extern cvar_t	z_skel_debug, z_skel_animlod, z_skel_animlod_dist, z_skel_share;
void		R_DrawSkelModel (entity_t *e);
void		GLSkel_CreateShaders (void);
void		Zero_SkelAddTestEntity (void);
void		Zero_SkelInit (void);
void		Zero_SkelClearCache (void);
void		Zero_SkelDropTestEnts (void);	/* r_skel.c: before the model entries are wiped */

/* decals (r_decal.c, written by ChatGPT/Codex task K, wired by Claude) */
enum { ZDECAL_BULLET, ZDECAL_BLOOD, ZDECAL_SCORCH };
void		R_Decals_Init (void);
void		R_Decals_CreateShaders (void);
void		R_Decals_Clear (void);
void		R_Decals_Draw (void);
qboolean	R_DecalProject (const vec3_t pos, const vec3_t normal, int kind, float size);
void		R_DecalImpact (const vec3_t pos, int kind);
void		Zero_FxStyleParticles (void);	/* r_part.c: re-pick particle texture for z_fx_style */

/* server behaviour trace (zero_svtrace.c) */
float		Zero_GameRandom (void);
void		Zero_SvTraceFrame (void);
void		Zero_ScriptFrame (void);	/* z_script */
qboolean	Zero_ScriptOwnsKeys (void);
void		Zero_SvTraceInit (void);
int		Zero_SkelNumAttachments (const entity_t *e);
int		Zero_SkelNumHitboxes (const entity_t *e);
qboolean	Zero_SkelAttachmentWorld (entity_t *e, const char *name, vec3_t out_origin, vec3_t out_forward, vec3_t out_right, vec3_t out_up);
qboolean	Zero_SkelAttachmentIndexWorld (entity_t *e, int idx, vec3_t out_origin, vec3_t out_axes[3]);
qboolean	Zero_SkelHitboxWorld (entity_t *e, int idx, int *out_group, vec3_t out_center, vec3_t out_half_axis[3], vec3_t out_corners[8], vec3_t out_aabb_mins, vec3_t out_aabb_maxs);
void		V_ExplosionKick (const vec3_t org);
void		R_BoomExplosion (const vec3_t org, qboolean is_tar);

/* render stage profiler (zero_profile.c) */
enum { ZP_VIEWSETUP, ZP_SETUP, ZP_WORLD, ZP_SHADOWS, ZP_ENTS, ZP_WATER, ZP_ALPHAENTS, ZP_DLIGHTS, ZP_PARTICLES, ZP_VIEWMODEL, ZP_DEBUG, ZP_POST, ZP_NUMSTAGES };
extern int	zp_active;
void		Zero_ProfStageMark (int stage);
void		Zero_BenchStages_f (void);
#define ZPROF(stage)	do { if (zp_active) Zero_ProfStageMark (stage); } while (0)

struct entity_s;
int		R_GetRenderMode (const struct entity_s *ent);
void		R_SetRenderMode (int mode);

void		Zero_GameAPI_Init (void);
qboolean	Zero_SvTraceHold (void);
int		Zero_GameRandInt (void);
struct edict_s;
qboolean	ZeroLua_ClaimSpawn (struct edict_s *ent, const char *classname);
void		ZeroLua_Abandon (void);
void		ZeroLuaCL_Init (void);
void		Zero_PhysInit (void);
void		Zero_PhysReset (void);
void		Zero_PhysAfterLoad (void);
void		Zero_PhysServerFrame (void);
qboolean	Zero_PhysAddProp (struct edict_s *e, int shape, const float *half, float mass);
void		Zero_PhysRemoveProp (struct edict_s *e);
qboolean	Zero_PhysImpulse (struct edict_s *e, const float *impulse, const float *at);
void		Zero_PhysBlast (const float *origin, float radius, float force);
void		ZeroLuaCL_Open (void);
void		ZeroLuaCL_Close (void);
void		ZeroLuaCL_Reload (void);
void		ZeroLuaCL_Draw (void);
void		Zero_GameMapEnd (void);
/* zero_pmove_sv.c: player movement through zero_pmove (shared with client prediction) */
void		Zero_PmoveInit (void);
qboolean	Zero_PmoveActive (void);
void		Zero_PmoveClientThink (void);
void		Zero_PmovePhysics (struct edict_s *ent, double dt);
void		Zero_PmoveClientReset (int clientnum);
void		Zero_PmoveClientConnect (int clientnum);
void		Zero_PmoveClientCaps (int clientnum, int caps);
void		Zero_PmoveNewMap (void);
qboolean	Zero_PmoveClientDriven (int clientnum);
void		Zero_PmoveFrame (void);
void		Zero_PmoveReadMoves (void);
void		Zero_PmoveLegacyMove (void);
void		Zero_PmoveWriteSnapshot (struct client_s *client, struct sizebuf_s *m);
/* zero_lagcomp_sv.c: lag compensation */
void		Zero_LagCompInit (void);
void		Zero_LagCompNewMap (void);
void		Zero_LagCompRecord (void);
void		Zero_LagCompCommand (struct edict_s *shooter, double view_time);
qboolean	Zero_LagCompHit (struct edict_s *e, const float endpos[3], int *group, const char **part, float point[3], float dir[3]);
/* zero_game_lua.c: player weapons in Lua */
qboolean	ZeroLua_PlayerInput (struct edict_s *ent, double dt);
void		ZeroLua_ApplyViewModel (struct edict_s *ent);
/* zero_pred_cl.c: client side prediction */
void		Zero_ClPredInit (void);
void		Zero_ClPredReset (void);
int		Zero_ClPredCaps (void);
qboolean	Zero_ClPredParse (int subtype);
qboolean	Zero_ClPredSendMove (const usercmd_t *cmd);
void		Zero_ClPredApply (void);
int		Zero_ClLagGetMessage (void);
void		Zero_SkelFlushEvents (void);	/* r_skel.c */
/* zero_skel_sv.c: skeletal pose on the server (hitboxes, attachments) */
void Zero_SkelSvReset (void);

#endif
