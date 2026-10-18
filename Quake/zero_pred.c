/* Original Zero Engine prediction core. GPL-2.0-or-later. */
#include "zero_pred.h"
#include <math.h>
#include <string.h>

static int after(unsigned a,unsigned b)
{ unsigned delta=a-b; return delta!=0 && delta<0x80000000u; }
static int covered(const zpred_t *p)
{
    unsigned pending=p->latest-p->ack,i;
    if(pending>ZPRED_CMDS) return 0;
    for(i=1;i<=pending;i++) {
        unsigned seq=p->ack+i; const zpred_entry_t *e=&p->commands[seq&(ZPRED_CMDS-1)];
        if(!e->valid || e->sequence!=seq) return 0;
    }
    return 1;
}
static void clear_offset(zpred_t *p)
{ p->offset[0]=p->offset[1]=p->offset[2]=0; p->smooth_started=0; }
static double factor(const zpred_t *p,double now)
{
    double f;
    if(!p->smooth_started) return 1;
    f=1-(now-p->smooth_start)/0.1;
    return f<0 ? 0 : f>1 ? 1 : f;
}
void zpred_init(zpred_t *p)
{ if(p) memset(p,0,sizeof(*p)); }
unsigned zpred_push_cmd(zpred_t *p,const zpm_cmd_t *cmd)
{
    unsigned seq; zpred_entry_t *e;
    if(!p||!cmd) return 0;
    seq=++p->latest; e=&p->commands[seq&(ZPRED_CMDS-1)];
    e->sequence=seq; e->valid=1; e->cmd=*cmd;
    if(p->latest-p->ack>ZPRED_CMDS) {
        p->disabled=1; p->have_prediction=0; p->correction_pending=0; clear_offset(p);
    }
    return seq;
}
void zpred_ack(zpred_t *p,unsigned ack,const zpm_state_t *st)
{
    if(!p||!st || after(ack,p->latest)) return;
    if(p->have_server && !after(ack,p->ack)) return;
    if(!p->have_server && ack!=0 && !after(ack,p->ack)) return;
    /* Save the last presented physics origin at a known command position.
     * Reconcile at that SAME command, not at the latest newly pushed command. */
    if(p->have_prediction && !after(ack,p->predicted_sequence)) {
        if(!p->correction_pending) {
            p->correction_sequence=p->predicted_sequence;
            memcpy(p->correction_old,p->predicted.origin,sizeof(p->correction_old));
        }
    } else { p->correction_pending=0; clear_offset(p); }
    if(p->have_prediction && !after(ack,p->predicted_sequence)) p->correction_pending=1;
    p->server=*st; p->ack=ack; p->have_server=1;
    p->disabled=!covered(p);
    if(p->disabled) { p->have_prediction=0; p->correction_pending=0; clear_offset(p); }
}
static void reconcile(zpred_t *p,const zpm_state_t *at_same_command)
{
    float delta[3]; double magnitude=0,remaining=p->have_now ? factor(p,p->last_now) : 1; int i;
    for(i=0;i<3;i++) {
        delta[i]=(float)(p->correction_old[i]-at_same_command->origin[i]+p->offset[i]*remaining);
        magnitude+=(double)delta[i]*delta[i];
    }
    if(isfinite(magnitude) && magnitude<32.0*32.0) {
        memcpy(p->offset,delta,sizeof(delta)); p->smooth_start=p->last_now; p->smooth_started=p->have_now;
    } else clear_offset(p);
    p->correction_pending=0;
}
void zpred_predict(zpred_t *p,const zpm_params_t *prm,zpm_trace_fn tr,zpm_contents_fn ct,void *user,zpm_state_t *out)
{
    zpm_state_t state; unsigned i,pending;
    if(!p||!out) return;
    if(!p->have_server) { memset(out,0,sizeof(*out)); return; }
    if(!prm||!tr||!ct || !covered(p)) {
        p->disabled=1; p->have_prediction=0; p->correction_pending=0; clear_offset(p); *out=p->server; return;
    }
    p->disabled=0; state=p->server; pending=p->latest-p->ack;
    if(p->correction_pending && p->correction_sequence==p->ack) reconcile(p,&state);
    for(i=1;i<=pending;i++) {
        unsigned seq=p->ack+i;
        p->replay_time=state.time; p->replay_active=1;
        if(p->premove) p->premove(user,&state,&p->commands[seq&(ZPRED_CMDS-1)].cmd);
        zpm_move(&state,&p->commands[seq&(ZPRED_CMDS-1)].cmd,prm,tr,ct,user);
        p->replay_active=0;
        if(p->correction_pending && seq==p->correction_sequence) reconcile(p,&state);
    }
    if(p->correction_pending) { p->correction_pending=0; clear_offset(p); }
    p->predicted=state; p->predicted_sequence=p->latest; p->have_prediction=1; *out=state;
}
void zpred_smoothed_origin(zpred_t *p,double now,float out[3])
{
    const float *base; double f; int i;
    if(!p||!out) return;
    base=p->have_prediction && !p->disabled ? p->predicted.origin : p->server.origin;
    if(!isfinite(now)) { memcpy(out,base,3*sizeof(float)); return; }
    if(p->have_now && now<p->last_now) clear_offset(p);
    if(!p->smooth_started) { p->smooth_start=now; p->smooth_started=1; }
    f=factor(p,now);
    for(i=0;i<3;i++) out[i]=(float)(base[i]+p->offset[i]*f);
    p->last_now=now; p->have_now=1;
}
