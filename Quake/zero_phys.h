/*
Zero Engine -- zero_phys: small deterministic rigid-body core (GPL v2 or later)

Independent implementation (XPBD-style position solver, Müller et al. 2020
"Detailed Rigid Body Simulation with Extended Position Based Dynamics").
No engine headers: the world's collision comes in through a point-trace
callback (the engine's BSP hull 0), so the same core runs in tests.

Shapes (all in body-local space, Quake units):
  ZPHYS_SPHERE   size[0] = radius
  ZPHYS_CAPSULE  size[0] = radius, size[1] = half length of the straight part,
                 along the body's local +X axis
  ZPHYS_BOX      size = half extents

Memory: the caller allocates zphys_world_size() bytes; nothing is malloc'ed.
Determinism: fixed iteration order, no randomness; the same inputs on the same
build give the same zphys_hash().
*/

#ifndef ZERO_PHYS_H
#define ZERO_PHYS_H

#include <stddef.h>
#include <stdint.h>

enum { ZPHYS_SPHERE, ZPHYS_CAPSULE, ZPHYS_BOX };

typedef struct zphys_world_s zphys_world_t;

typedef struct
{
	float	fraction;	/* 1 = no hit */
	float	endpos[3];
	float	normal[3];
	int	startsolid, allsolid;
} zphys_hit_t;

/* point trace through the static world */
typedef void (*zphys_trace_fn) (void *user, const float start[3], const float end[3], zphys_hit_t *out);

typedef struct
{
	int	substeps;		/* per zphys_step, default 8 */
	float	friction;		/* static/dynamic, default 0.6 */
	float	linear_damping;		/* per second, default 0.05 */
	float	angular_damping;	/* per second, default 0.15 */
	float	sleep_speed;		/* units/s under which a body counts as quiet, default 3 */
	float	sleep_time;		/* quiet seconds before sleeping, default 0.6 */
} zphys_params_t;

size_t		zphys_world_size (int max_bodies, int max_joints);
zphys_world_t	*zphys_world_init (void *mem, size_t size, int max_bodies, int max_joints);
void		zphys_set_world (zphys_world_t *w, zphys_trace_fn fn, void *user, const float gravity[3]);
zphys_params_t	*zphys_params (zphys_world_t *w);

/* returns the body index or -1 (full / bad args). mass <= 0 = static body */
int	zphys_add_body (zphys_world_t *w, int shape, const float size[3], float mass,
		const float pos[3], const float rot_quat[4] /* x y z w */);
void	zphys_remove_body (zphys_world_t *w, int body);
void	zphys_set_velocity (zphys_world_t *w, int body, const float vel[3], const float angvel[3]);

/* ball joint at anchor_world with a swing cone around twist_axis_world and a
   twist range around it (degrees). Bodies joined this way do not collide with each other.
   swing_deg < 0 = no swing limit; twist_min > twist_max = no twist limit. */
int	zphys_add_joint (zphys_world_t *w, int a, int b, const float anchor_world[3],
		const float twist_axis_world[3], float swing_deg, float twist_min_deg, float twist_max_deg);

/* muscle: pull body b towards rel_quat (b's rotation expressed in a's frame,
   i.e. conj(qa) * qb) by `strength` of the error per substep (0 = off, 1 = rigid),
   and damp their relative spin by `damping` per second. */
int	zphys_find_joint (const zphys_world_t *w, int a, int b);
void	zphys_joint_drive (zphys_world_t *w, int joint, const float rel_quat[4], float strength, float damping);

void	zphys_apply_impulse (zphys_world_t *w, int body, const float impulse[3], const float at_world[3]);
void	zphys_wake (zphys_world_t *w, int body);

void	zphys_step (zphys_world_t *w, float dt);

void	zphys_get_body (const zphys_world_t *w, int body, float pos[3], float rot_quat[4], int *sleeping);
void	zphys_get_velocity (const zphys_world_t *w, int body, float vel[3], float angvel[3]);
int	zphys_num_awake (const zphys_world_t *w);
int	zphys_num_traces (const zphys_world_t *w);	/* world traces in the last step */
uint32_t zphys_hash (const zphys_world_t *w);

#endif
