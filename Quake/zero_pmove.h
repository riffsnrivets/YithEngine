/* Zero movement core; GPL-2.0-or-later. Derived from the Quake/Quakespasm
 * sv_user.c, sv_phys.c, mathlib.c in reference/ (id Software and contributors).
 * C99, libc + math only. No allocation, engine globals or engine headers. */
#ifndef ZERO_PMOVE_H
#define ZERO_PMOVE_H
#ifdef __cplusplus
extern "C" {
#endif

/* Prefixed constants retain the Quake wire/game values; never redefine engine macros. */
enum { ZPM_FL_ONGROUND=512, ZPM_FL_WATERJUMP=2048, ZPM_FL_JUMPRELEASED=4096 };
enum { ZPM_MOVETYPE_NONE=0, ZPM_MOVETYPE_WALK=3, ZPM_MOVETYPE_FLY=5, ZPM_MOVETYPE_NOCLIP=8 };
enum { ZPM_CONTENTS_EMPTY=-1, ZPM_CONTENTS_SOLID=-2, ZPM_CONTENTS_WATER=-3,
       ZPM_CONTENTS_SLIME=-4, ZPM_CONTENTS_LAVA=-5 };
enum { ZPM_BUTTON_ATTACK=1, ZPM_BUTTON_JUMP=2 };

typedef struct {
    float fraction, endpos[3], normal[3];
    int startsolid, allsolid, ent; /* -1 = world, >=0 caller entity id */
    /* Appended: 0 = BSP/world (default); 1 = non-BSP collider. Needed by FlyMove. */
    int nonbsp;
    /* Appended (engine integration): host sets 1 when the trace reported an entity
       (Quake trace.ent != NULL); used only for the host's impact hook. */
    int hit;
} zpm_trace_t;
typedef void (*zpm_trace_fn)(void *user, const float start[3], const float mins[3],
                             const float maxs[3], const float end[3], zpm_trace_t *out);
typedef int (*zpm_contents_fn)(void *user, const float p[3]);

typedef struct {
    float origin[3], velocity[3], angles[3]; /* angles = v_angle */
    float mins[3], maxs[3];
    int flags, movetype;
    float teleport_time, waterlevel, watertype;
    float jump_speed_z; /* additive QC jump impulse; 0 disables jump/swim helper */
    /* Appended state: omitted by the task sketch, but needed for replay parity.
     * Zero initialization is supported. view_ofs.z=0 means exactly zero, not 22.
     * Capture these from the server and include them in checkpoints. */
    double time;                 /* command START server time, advanced by msec/1000 */
    float oldorigin[3], movedir[3], view_ofs[3];
    float body_angles[3], punchangle[3];
    int fixangle, dead, solid;   /* solid: Quake value, normal player is 3 */
    int groundent;              /* last BSP ground id, -1 = world; meaningful if grounded */
} zpm_state_t;
typedef struct { float forwardmove, sidemove, upmove, angles[3]; int buttons; float msec; } zpm_cmd_t;
typedef struct { float gravity, friction, edgefriction, stopspeed, maxspeed, accelerate; } zpm_params_t;

/* Standard profile: sv_altnoclip=1, sv_nostep=0, sv_maxvelocity=2000,
 * cl_rollangle=2, cl_rollspeed=200; default server gravity already includes any
 * per-entity gravity multiplier. No trigger/think/touch/health side effects.
 * Callbacks are deterministic, swept AABB (mins=maxs=0 = point), normal unit
 * length; startsolid/allsolid must follow SV_Move. tr may not mutate s/p/cmd.
 * 0 < msec <= 100; invalid/nonfinite command/params or unsupported movetype = no-op.
 * Same executable, floating point mode, inputs and callback answers => bit-identical.
 * Do not use fast-math, reassociation or FMA contraction in either participant. */
void zpm_move(zpm_state_t *s, const zpm_cmd_t *cmd, const zpm_params_t *p,
              zpm_trace_fn tr, zpm_contents_fn ct, void *user);

/* ---- Engine (server) integration: the same code split at the points where
   NetQuake runs QuakeC in between, with hooks where it runs touch functions. ---- */
typedef struct {
    /* SV_Impact point in SV_FlyMove / SV_PushEntity. Return nonzero if the mover
       was removed (stops the move like `if (ent->free) break`). The hook may change s. */
    int  (*impact)(void *user, zpm_state_t *s, const zpm_trace_t *t);
    /* SV_LinkEdict (ent, true) inside SV_PushEntity (trigger touches). May change s. */
    void (*pushed)(void *user, zpm_state_t *s);
} zpm_host_t;

/* SV_ClientThink (movement intent, angles, punch) for dt seconds; copies cmd->angles to s->angles */
void zpm_think(zpm_state_t *s, const zpm_cmd_t *cmd, const zpm_params_t *p,
               zpm_trace_fn tr, zpm_contents_fn ct, void *user, double dt);
/* SV_Physics_Client movement after PreThink/CheckVelocity/RunThink: water, gravity,
   stuck, walk/fly/noclip. Does not clamp velocity and does not advance s->time. */
void zpm_physics(zpm_state_t *s, const zpm_params_t *p, zpm_trace_fn tr, zpm_contents_fn ct,
                 void *user, double dt, const zpm_host_t *host);

#ifdef __cplusplus
}
#endif
#endif
