/* GPL-2.0-or-later. Fixed-size prediction/reconciliation; no allocation. */
#ifndef ZERO_PRED_H
#define ZERO_PRED_H
#include "zero_pmove.h"
#include <limits.h>
#if UINT_MAX != 0xffffffffu
#error zero_pred requires 32-bit unsigned sequence numbers
#endif
#ifdef __cplusplus
extern "C" {
#endif
#define ZPRED_CMDS 128	/* power of two; 64 in the task spec, 128 for 125 cmd/s at 1 s of ping */

typedef struct {
    unsigned sequence;
    int valid;
    zpm_cmd_t cmd;
} zpred_entry_t;
/* Public size for caller-owned stack/arena storage. Fields are diagnostic only;
 * do not edit after init. sizeof(zpred_t) is not a wire/save format. */
typedef struct zpred_s {
    zpred_entry_t commands[ZPRED_CMDS];
    unsigned latest, ack, predicted_sequence, correction_sequence;
    int have_server, have_prediction, disabled, correction_pending;
    zpm_state_t server, predicted;
    float correction_old[3], offset[3];
    double smooth_start, last_now;
    int have_now, smooth_started;
    double replay_time; /* read-only command-start time for time-aware world callbacks */
    int replay_active;  /* true only while zpred_predict is calling zpm_move */
    /* Engine integration (optional): called before each replayed command, e.g. to
       carry the player on a moving platform the way the server's pushers will. */
    void (*premove)(void *user, zpm_state_t *s, const zpm_cmd_t *cmd);
} zpred_t;

void zpred_init(zpred_t *p);
/* First returned sequence is 1. Modulo-2^32, including sequence 0 after wrap.
 * Validate/quantize cmd BEFORE push; replay uses the transmitted values exactly. */
unsigned zpred_push_cmd(zpred_t *p,const zpm_cmd_t *cmd);
/* Bootstrap with ack=0 before first command. Stale/duplicate/future ACKs ignored.
 * Every snapshot is the COMPLETE state after exactly that command.
 * No more than 2^31-1 unacknowledged sequence positions are permitted. */
void zpred_ack(zpred_t *p,unsigned ack,const zpm_state_t *st);
void zpred_predict(zpred_t *p,const zpm_params_t *prm,zpm_trace_fn tr,zpm_contents_fn ct,void *user,zpm_state_t *out);
/* Call predict after ACK, then this function every drawn frame. Physics state is
 * never smoothed. Small (<32 Euclidean units) correction decays linearly in 0.1s;
 * first call supplies the time anchor if no prior render timestamp exists.
 * Rewinding now clears the cosmetic offset. now does NOT drive simulation. */
void zpred_smoothed_origin(zpred_t *p,double now,float out[3]);
#ifdef __cplusplus
}
#endif
#endif
