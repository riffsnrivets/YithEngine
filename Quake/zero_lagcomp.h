/* Zero Engine lag compensation core. Original implementation, GPL-2.0-or-later.
 * C99, libc + math, caller-owned storage, no allocation or engine dependencies.
 * No Half-Life/Source SDK implementation or headers are used. */
#ifndef ZERO_LAGCOMP_H
#define ZERO_LAGCOMP_H
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZLC_MAX_ENTS 600
#define ZLC_HISTORY 64
#define ZLC_DEFAULT_MAXUNLAG 0.2
enum {
    ZLC_F_TELEPORTED = 1,      /* discontinuity ENTERING this sample */
    ZLC_F_ANIM_RESTARTED = 2   /* same sequence restarted; do not lerp its phase */
};

typedef struct {
    float origin[3], angles[3], mins[3], maxs[3];
    int frame;
    double seq_time;
    int flags; /* ZLC metadata, NOT edict FL_* bits */
} zlc_record_t;
typedef struct zlc_s zlc_t;
typedef void (*zlc_move_fn)(void *user, int ent, const zlc_record_t *r);
/* Optional live-state reader; 1 = valid record, 0 = absent/ineligible entity.
 * Same user as rewind's move callback. Preserve all record bytes if byte-exact
 * restore is desired; the core copies the complete backup with memcpy. */
typedef int (*zlc_read_fn)(void *user, int ent, zlc_record_t *out);

/* max_ents is slot count (valid ids 0..max_ents-1), range 1..600.
 * zlc_size returns 0 on invalid capacity. No hidden allocation.
 * Buffer must satisfy zlc_alignment() (malloc alignment or an appropriate union).
 * Invalid size/alignment/capacity returns NULL without touching mem.
 * Keep the arena at a fixed address; do not memcpy/relocate it or reinitialize
 * an active session. Call restore before releasing its storage. */
size_t zlc_size(int max_ents);
size_t zlc_alignment(void);
zlc_t *zlc_init(void *mem, size_t size, int max_ents);
/* Reset map/clock history; 0 during a rewind, 1 on success. Reader is retained. */
int zlc_reset(zlc_t *w);
/* Set before a session. NULL = latest recorded sample IS the current state.
 * Use a reader whenever the live world may differ since the last history tick.
 * Returns 0 if invalid/active. */
int zlc_set_reader(zlc_t *w, zlc_read_fn read);
/* Conservative broadphase padding, default 1 unit. Increase for known skeletal
 * hitbox overhang beyond edict bounds (or a swept shot radius). Does not enlarge
 * the final hit test. Nonfinite/negative/active -> 0, otherwise 1. */
int zlc_set_padding(zlc_t *w, float padding);

/* One record/entity/tick; finite, mins<=maxs. Same timestamp replaces newest;
 * older timestamps/invalid records are ignored. During rewind recording is
 * ignored (do not put rewound states in history). Backward clock: reset first. */
void zlc_record(zlc_t *w, double server_time, int ent, const zlc_record_t *r);
/* MUST be called on delete/reuse, model identity change or eligibility loss.
 * During an active session also cancels that slot's pending restore. */
void zlc_forget(zlc_t *w, int ent);
/* 0 = no history/invalid input, out unchanged; 1 = known state.
 * Outside history clamps to oldest/newest; never extrapolates. Position/bounds
 * lerp, angles shortest arc normalized [0,360) at intermediate times only.
 * Before a teleported sample: hold predecessor, select new state at its timestamp.
 * Animation phase lerps only if frame matches, phase is nondecreasing and newer
 * sample has no ANIM_RESTARTED bit; otherwise hold predecessor frame/phase.
 * seq_time is UNWRAPPED elapsed time as ZSV_Time, not modulo-loop phase. */
int zlc_state_at(const zlc_t *w, int ent, double t, zlc_record_t *out);

/* latency = server-measured RTT seconds, lerp = server-validated interpolation.
 * cmd_time must already be validated/mapped to server clock by the host.
 * clamp(cmd_time - latency/2 - lerp, now-maxunlag, now).
 * Invalid/negative latency/lerp = 0; invalid/negative maxunlag = no rewind;
 * invalid cmd_time = now; invalid now returns 0. This does NOT authenticate packets. */
double zlc_target_time(double cmd_time, double latency, double lerp, double maxunlag, double now);

/* Segment vs UNION AABB of past and LIVE states, expanded by configured padding.
 * Bounds are world-axis offsets from origin (host must bound skeletal geometry).
 * shooter -1 = none, otherwise an excluded entity id. Increasing id move order.
 * Returns moved count, or -1 for invalid input, nested session, invalid live data,
 * or insufficient output capacity. Failure performs NO moves. Do not truncate
 * candidates when moved[] is too small. A zero-candidate result opens no session.
 * History whose newest sample precedes t is stale: leave that entity LIVE.
 * Caller must pass a target from zlc_target_time; this function has no now or
 * maxunlag argument and does not independently authenticate/clamp shot times.
 * Callbacks must not reenter mutating APIs or longjmp. Single simulation thread.
 * End this session with restore before ANY simulation/think/touch/network update. */
int zlc_rewind(zlc_t *w, double t, const float ray_start[3], const float ray_end[3],
               int shooter, zlc_move_fn move, void *user, int *moved, int max_moved);
/* Restore ALL internally selected, still-live slots, in reverse order. moved/n
 * are retained for API compatibility/diagnostics; never trusted for rollback.
 * NULL move uses the original move/user pair; otherwise host provides its
 * restore callback/user. No active session = no-op (safe repeated cleanup).
 * Move/relink callbacks must not run physics/touch or emit animation events. */
void zlc_restore(zlc_t *w, zlc_move_fn move, void *user, const int *moved, int n);
int zlc_session_active(const zlc_t *w);

#ifdef __cplusplus
}
#endif
#endif
