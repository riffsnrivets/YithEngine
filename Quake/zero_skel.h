/* Zero Engine skeletal core. Original implementation, C99, libc + libm only.
 * IQM v2 reference: https://github.com/lsalzman/iqm (iqm.txt / iqm.h).
 * No engine or Half-Life SDK dependencies. */
#ifndef ZERO_SKEL_H
#define ZERO_SKEL_H
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
#define ZSKEL_MAX_BONES 128
#define ZSKEL_MAX_SEQUENCES 256
#define ZSKEL_MAX_MESHES 256
#define ZSKEL_MAX_ARRAYS 32
#define ZSKEL_MAX_EVENTS 256
#define ZSKEL_MAX_ATTACHMENTS 64
#define ZSKEL_MAX_HITBOXES 64
#define ZSKEL_MAX_BODYGROUPS 32
#define ZSKEL_MAX_BODY_CHOICES 32
#define ZSKEL_NAME 96
#define ZSKEL_PARAM 256
#define ZSKEL_MAX_BYTES ((size_t)256 * 1024 * 1024)

enum { ZSKEL_OK = 0, ZSKEL_INVALID = -1, ZSKEL_LIMIT = -2,
       ZSKEL_NOMEM = -3, ZSKEL_SYNTAX = -4, ZSKEL_NOT_FOUND = -5 };
typedef void *(*zskel_alloc_fn)(size_t bytes);
typedef void (*zskel_free_fn)(void *ptr);
typedef struct { float position[3], rotation[4], scale[3]; } zskel_pose_t;
/* Row-major affine matrices, column vectors: result = M * [x y z 1]. */
typedef struct { float m[3][4]; } zskel_mat34_t;
typedef struct { char name[ZSKEL_NAME]; int parent; zskel_pose_t bind; } zskel_joint_t;
typedef struct {
    char name[ZSKEL_NAME], activity[ZSKEL_NAME];
    uint32_t first_frame, num_frames;
    float fps;
    int loop;
} zskel_sequence_t;
typedef struct {
    char name[ZSKEL_NAME], material[ZSKEL_NAME];
    uint32_t first_vertex, num_vertices, first_triangle, num_triangles;
} zskel_mesh_t;
/* Data remains little-endian IQM bytes in model.iqm_data, including triangles.
 * Standard position/UV/normal/tangent = float; indices/weights/color = ubyte.
 * Custom arrays are retained, not interpreted. */
typedef struct { uint32_t type, format, size, offset; } zskel_array_t;
typedef struct { int sequence; uint32_t frame; char name[ZSKEL_NAME], params[ZSKEL_PARAM]; } zskel_event_t;
typedef struct { char name[ZSKEL_NAME]; int bone; float offset[3]; } zskel_attachment_t;
typedef struct { int group, bone; float mins[3], maxs[3]; } zskel_hitbox_t;
typedef struct { int enabled, bone, axis; float min_degrees, max_degrees; } zskel_controller_t;
typedef struct { char name[ZSKEL_NAME]; int count, meshes[ZSKEL_MAX_BODY_CHOICES]; } zskel_bodygroup_t;
/* Affine box: center +/- each half_axis. This preserves shear exactly;
 * under nonuniform parent scale it is a parallelepiped, not an orthogonal OBB. */
typedef struct { int group; float center[3], half_axis[3][3], corners[8][3]; } zskel_obb_t;
typedef struct {
    int num_bones, num_sequences, num_meshes, num_arrays;
    uint32_t num_frames, num_vertices, num_triangles, triangles_offset;
    zskel_joint_t joints[ZSKEL_MAX_BONES];
    zskel_mat34_t inverse_bind[ZSKEL_MAX_BONES];
    zskel_sequence_t sequences[ZSKEL_MAX_SEQUENCES];
    zskel_mesh_t meshes[ZSKEL_MAX_MESHES];
    zskel_array_t arrays[ZSKEL_MAX_ARRAYS];
    int num_events, num_attachments, num_hitboxes, num_bodygroups;
    zskel_event_t events[ZSKEL_MAX_EVENTS];
    zskel_attachment_t attachments[ZSKEL_MAX_ATTACHMENTS];
    zskel_hitbox_t hitboxes[ZSKEL_MAX_HITBOXES];
    zskel_controller_t controllers[4];
    zskel_bodygroup_t bodygroups[ZSKEL_MAX_BODYGROUPS];
    char lod[2][ZSKEL_PARAM];
    zskel_pose_t *frames; /* frame-major, num_frames * num_bones */
    const unsigned char *iqm_data;
    size_t iqm_size;
    void *storage; /* one allocation; caller owns and frees with matching free */
} zskel_model_t;

/* Success makes one alloc call (NULL = malloc); input can then be discarded.
 * Failure leaves out unchanged and makes no allocation except allocation failure.
 * out must not own a previous model: release it before successful replacement.
 * Limits are intentional resource limits. All public structs are trusted after load;
 * do not feed arbitrary manually corrupted model structs to evaluation routines. */
int zskel_load_iqm(const void *buf, size_t len, zskel_model_t *out, zskel_alloc_fn alloc);
void zskel_release(zskel_model_t *m, zskel_free_fn dealloc);
/* Transactional, cold path uses malloc/free. Appends metadata, replaces sequence
 * overrides/controllers/LODs. Empty/comment lines allowed; unknown commands fail.
 * Quoted names/params supported, with backslash escaping quote/backslash.
 * No loop token in a sequence directive explicitly means nonlooping. */
int zskel_parse_zsk(const char *text, zskel_model_t *m);
/* Seconds, negative time allowed (loop wraps, nonloop clamps). Invalid seq = error.
 * nlerp follows the shortest quaternion arc. Buffers hold num_bones elements. */
int zskel_eval_pose(const zskel_model_t *m, int seq, double time, zskel_pose_t *out);
int zskel_blend(const zskel_model_t *m, const zskel_pose_t *a, const zskel_pose_t *b, float t, zskel_pose_t *out);
/* Per-bone override layer, clamp(t) * clamp(weights[i]), each in [0,1];
 * NULL weights = all 1.
 * blend/layer permit exact out==a or out==b, not partial overlaps. */
int zskel_blend_layer(const zskel_model_t *m, const zskel_pose_t *a, const zskel_pose_t *b, float t, const float *weights, zskel_pose_t *out);
/* value is degrees clamped to declared range, not normalized [0,1].
 * Local postrotation: pitch = +Y, yaw = +Z, roll = +X (right-handed).
 * Repeated calls accumulate: apply once after fresh eval/blend each frame. */
int zskel_apply_controller(const zskel_model_t *m, int ctl, float value, zskel_pose_t *local);
/* out_model required, out_skin optional; arrays must be distinct. */
int zskel_build_matrices(const zskel_model_t *m, const zskel_pose_t *local, zskel_mat34_t *out_model, zskel_mat34_t *out_skin);
/* axes[axis][component] are transformed local basis vectors, retaining scale/shear. */
int zskel_attachment(const zskel_model_t *m, const zskel_mat34_t *model, int idx, float origin[3], float axes[3][3]);
int zskel_hitbox(const zskel_model_t *m, const zskel_mat34_t *model, int idx, zskel_obb_t *out);
typedef void (*zskel_event_fn)(const zskel_event_t *event, double occurrence_seconds, void *user);
/* Chronological events in (t0,t1], with stable declaration order for ties.
 * Loop duration = num_frames/fps. Absolute times count every crossed loop.
 * For t0>t1 on a loop, advance t1 by the smallest positive number of periods
 * putting it after t0 (phase-style wrap). Equal endpoints mean no events.
 * Nonloop t0>t1 is invalid. Max 1,000,000 callbacks/call; returns LIMIT before
 * invoking any callback if exceeded. Times beyond 2^48 frame units return LIMIT.
 * Callbacks must not mutate/release m. Return OK, not event count. */
int zskel_events_between(const zskel_model_t *m, int seq, double t0, double t1, zskel_event_fn cb, void *user);
#ifdef __cplusplus
}
#endif
#endif
