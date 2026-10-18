/* Original Zero Engine lag compensation, GPL-2.0-or-later.
 * History is immutable during sessions; live backups are separate from history.
 * Fixed bounded scans only; no heap, engine globals or platform APIs. */
#include "zero_lagcomp.h"
#include <math.h>
#include <string.h>
#include <stdint.h>
#include <float.h>

#define ZLC_MAGIC UINT32_C(0x5a4c4331)
typedef struct {
    int next, count, selected;
    double times[ZLC_HISTORY];
    zlc_record_t records[ZLC_HISTORY];
    zlc_record_t saved, staged;
} zlc_slot_t;
struct zlc_s {
    uint32_t magic;
    int max_ents, active;
    zlc_read_fn read;
    zlc_move_fn move;
    void *user;
    zlc_slot_t *slots;
    float padding;
};
typedef union { zlc_t world; zlc_slot_t slot; } zlc_align_union_t;
typedef struct { char byte; zlc_align_union_t aligned; } zlc_align_probe_t;

size_t zlc_alignment(void)
{ return offsetof(zlc_align_probe_t,aligned); }
static size_t header_size(void)
{
    size_t a=zlc_alignment();
    return sizeof(zlc_t)+(a-sizeof(zlc_t)%a)%a;
}
size_t zlc_size(int max_ents)
{
    if(max_ents<1 || max_ents>ZLC_MAX_ENTS) return 0;
    return header_size()+(size_t)max_ents*sizeof(zlc_slot_t);
}
zlc_t *zlc_init(void *mem,size_t size,int max_ents)
{
    size_t needed=zlc_size(max_ents); zlc_t *w;
    if(!mem || !needed || size<needed || (uintptr_t)mem%zlc_alignment()) return NULL;
    memset(mem,0,needed);
    w=(zlc_t *)mem; w->magic=ZLC_MAGIC; w->max_ents=max_ents;
    w->slots=(zlc_slot_t *)((unsigned char *)mem+header_size());
    w->padding=1;
    return w;
}
static int valid_world(const zlc_t *w)
{ return w && w->magic==ZLC_MAGIC && w->max_ents>=1 && w->max_ents<=ZLC_MAX_ENTS; }
static int valid_ent(const zlc_t *w,int ent)
{ return valid_world(w) && ent>=0 && ent<w->max_ents; }
static int valid_record(const zlc_record_t *r)
{
    int i;
    if(!r || !isfinite(r->seq_time)) return 0;
    for(i=0;i<3;i++) if(!isfinite(r->origin[i]) || !isfinite(r->angles[i]) ||
        !isfinite(r->mins[i]) || !isfinite(r->maxs[i]) || r->mins[i]>r->maxs[i]) return 0;
    return 1;
}
int zlc_reset(zlc_t *w)
{
    if(!valid_world(w) || w->active) return 0;
    memset(w->slots,0,(size_t)w->max_ents*sizeof(*w->slots));
    w->move=NULL; w->user=NULL; return 1;
}
int zlc_set_reader(zlc_t *w,zlc_read_fn read)
{
    if(!valid_world(w) || w->active) return 0;
    w->read=read; return 1;
}
int zlc_set_padding(zlc_t *w,float padding)
{
    if(!valid_world(w) || w->active || !isfinite(padding) || padding<0) return 0;
    w->padding=padding; return 1;
}
void zlc_forget(zlc_t *w,int ent)
{
    zlc_slot_t *s;
    if(!valid_ent(w,ent)) return;
    s=&w->slots[ent]; s->next=0; s->count=0; s->selected=0;
}
void zlc_record(zlc_t *w,double server_time,int ent,const zlc_record_t *r)
{
    zlc_slot_t *s; int index;
    if(!valid_ent(w,ent) || w->active || !isfinite(server_time) || !valid_record(r)) return;
    s=&w->slots[ent];
    if(s->count) {
        index=(s->next+ZLC_HISTORY-1)%ZLC_HISTORY;
        if(server_time<s->times[index]) return;
        if(server_time==s->times[index]) { memcpy(&s->records[index],r,sizeof(*r)); return; }
    }
    index=s->next; s->times[index]=server_time; memcpy(&s->records[index],r,sizeof(*r));
    s->next=(index+1)%ZLC_HISTORY; if(s->count<ZLC_HISTORY) s->count++;
}
static float lerp_float(float a,float b,double f)
{ return (float)((1-f)*(double)a+f*(double)b); }
static float lerp_angle(float a,float b,double f)
{
    double d=fmod((double)b-(double)a,360.0),value;
    if(d>180) d-=360;
    if(d< -180) d+=360;
    value=fmod((double)a+f*d,360.0);
    if(value<0) value+=360;
    /* float rounding of 359.99999 must not violate [0,360). */
    return (float)value>=360.0f ? 0.0f : (float)value;
}
int zlc_state_at(const zlc_t *w,int ent,double t,zlc_record_t *out)
{
    const zlc_slot_t *s; int oldest,newest,i,left,right; double f,dt;
    const zlc_record_t *a,*b;
    if(!valid_ent(w,ent) || !out || !isfinite(t)) return 0;
    s=&w->slots[ent]; if(!s->count) return 0;
    oldest=(s->next+ZLC_HISTORY-s->count)%ZLC_HISTORY;
    newest=(s->next+ZLC_HISTORY-1)%ZLC_HISTORY;
    if(t<=s->times[oldest]) { memcpy(out,&s->records[oldest],sizeof(*out)); return 1; }
    if(t>=s->times[newest]) { memcpy(out,&s->records[newest],sizeof(*out)); return 1; }
    left=oldest;
    for(i=1;i<s->count;i++) {
        right=(oldest+i)%ZLC_HISTORY;
        if(t==s->times[right]) { memcpy(out,&s->records[right],sizeof(*out)); return 1; }
        if(t<s->times[right]) {
            a=&s->records[left]; b=&s->records[right];
            memcpy(out,a,sizeof(*out));
            if(b->flags&ZLC_F_TELEPORTED) return 1;
            dt=s->times[right]-s->times[left];
            /* Opposite near-DBL_MAX timestamps may overflow a subtraction.
             * Scaling halves first keeps their interpolation well-defined. */
            if(isfinite(dt)) f=(t-s->times[left])/dt;
            else f=(t*0.5-s->times[left]*0.5)/(s->times[right]*0.5-s->times[left]*0.5);
            for(i=0;i<3;i++) {
                out->origin[i]=lerp_float(a->origin[i],b->origin[i],f);
                out->angles[i]=lerp_angle(a->angles[i],b->angles[i],f);
                out->mins[i]=lerp_float(a->mins[i],b->mins[i],f);
                out->maxs[i]=lerp_float(a->maxs[i],b->maxs[i],f);
            }
            if(a->frame==b->frame && b->seq_time>=a->seq_time && !(b->flags&ZLC_F_ANIM_RESTARTED))
                out->seq_time=(1-f)*a->seq_time+f*b->seq_time;
            return 1;
        }
        left=right;
    }
    return 0;
}
double zlc_target_time(double cmd_time,double latency,double lerp,double maxunlag,double now)
{
    double lower,target;
    if(!isfinite(now)) return 0;
    if(!isfinite(maxunlag) || maxunlag<=0) return now;
    if(!isfinite(cmd_time)) cmd_time=now;
    if(!isfinite(latency) || latency<0) latency=0;
    if(!isfinite(lerp) || lerp<0) lerp=0;
    lower=now-maxunlag; if(!isfinite(lower)) lower=-DBL_MAX;
    /* Clamp the command timestamp BEFORE subtraction too: a future timestamp
     * cannot cancel the server's measured latency/interpolation delay. */
    if(cmd_time>now) cmd_time=now;
    target=cmd_time-latency*0.5-lerp;
    if(target<lower) target=lower;
    if(target>now) target=now;
    return target;
}
static int near_segment(const zlc_record_t *past,const zlc_record_t *current,const float *start,const float *end,float padding)
{
    double enter=0,leave=1; int i;
    for(i=0;i<3;i++) {
        double lo=(double)past->origin[i]+past->mins[i],hi=(double)past->origin[i]+past->maxs[i];
        double c_lo=(double)current->origin[i]+current->mins[i],c_hi=(double)current->origin[i]+current->maxs[i];
        double delta=(double)end[i]-start[i],a,b,tmp;
        if(c_lo<lo) lo=c_lo;
        if(c_hi>hi) hi=c_hi;
        lo-=padding; hi+=padding;
        if(delta==0) { if(start[i]<lo || start[i]>hi) return 0; continue; }
        a=(lo-start[i])/delta; b=(hi-start[i])/delta;
        if(a>b) { tmp=a; a=b; b=tmp; }
        if(a>enter) enter=a;
        if(b<leave) leave=b;
        if(enter>leave) return 0;
    }
    return 1;
}
int zlc_rewind(zlc_t *w,double t,const float start[3],const float end[3],int shooter,
               zlc_move_fn move,void *user,int *moved,int max_moved)
{
    int i,count=0;
    if(!valid_world(w) || w->active || !isfinite(t) || !start || !end || !move ||
        shooter< -1 || shooter>=w->max_ents || max_moved<0 || (max_moved>0 && !moved)) return -1;
    for(i=0;i<3;i++) if(!isfinite(start[i]) || !isfinite(end[i])) return -1;
    /* Preflight EVERYTHING before moving anything, so capacity errors are atomic. */
    for(i=0;i<w->max_ents;i++) {
        zlc_slot_t *s=&w->slots[i]; int newest;
        s->selected=0;
        if(i==shooter || !s->count) continue;
        newest=(s->next+ZLC_HISTORY-1)%ZLC_HISTORY;
        /* Do not silently use arbitrarily old data when current history is
         * missing. state_at's standalone clamping remains useful for diagnostics. */
        if(t>s->times[newest] || !zlc_state_at(w,i,t,&s->staged)) continue;
        if(w->read) {
            memset(&s->saved,0,sizeof(s->saved));
            if(!w->read(user,i,&s->saved)) continue;
            if(!valid_record(&s->saved)) return -1;
        } else {
            memcpy(&s->saved,&s->records[newest],sizeof(s->saved));
        }
        if(!near_segment(&s->staged,&s->saved,start,end,w->padding)) continue;
        s->selected=1; count++;
    }
    if(count>max_moved) return -1;
    if(!count) return 0;
    w->active=1; w->move=move; w->user=user;
    count=0;
    for(i=0;i<w->max_ents;i++) if(w->slots[i].selected) moved[count++]=i;
    for(i=0;i<w->max_ents;i++) if(w->slots[i].selected) move(user,i,&w->slots[i].staged);
    return count;
}
void zlc_restore(zlc_t *w,zlc_move_fn move,void *user,const int *moved,int n)
{
    int i;
    (void)moved; (void)n;
    if(!valid_world(w) || !w->active) return;
    if(!move) { move=w->move; user=w->user; }
    for(i=w->max_ents-1;i>=0;i--) if(w->slots[i].selected) {
        move(user,i,&w->slots[i].saved); w->slots[i].selected=0;
    }
    w->active=0; w->move=NULL; w->user=NULL;
}
int zlc_session_active(const zlc_t *w)
{ return valid_world(w) && w->active; }
