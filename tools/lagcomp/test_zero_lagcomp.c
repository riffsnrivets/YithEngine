/* Standalone C99 tests. No engine, map, game VM or external SDK is loaded.
 * GPL-2.0-or-later. Test storage and fake entities are caller-owned fixed arrays. */
#include "zero_lagcomp.h"
#include "test_support/zero_pmove.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include <float.h>
#include <time.h>

typedef union {
    double d; void *p; zlc_record_t record; zlc_move_fn fn;
    unsigned char bytes[4*1024*1024];
} test_arena_t;
static test_arena_t arena_a,arena_b;
static int checks,failures;
#define CHECK(x) do {checks++;if(!(x)){printf("FAIL line %d: %s\n",__LINE__,#x);failures++;}}while(0)
typedef struct {
    zlc_record_t live[ZLC_MAX_ENTS];
    int alive[ZLC_MAX_ENTS],calls[ZLC_MAX_ENTS],order[ZLC_MAX_ENTS*2];
    int moves,reads;
} fake_world_t;

static int near(double a,double b,double eps) { return fabs(a-b)<=eps; }
static zlc_record_t record(float x,float y,float z)
{
    zlc_record_t r; int i;
    memset(&r,0,sizeof(r)); r.origin[0]=x;r.origin[1]=y;r.origin[2]=z;
    for(i=0;i<3;i++){r.mins[i]=-1;r.maxs[i]=1;}
    r.frame=1; return r;
}
static zlc_t *world(int count)
{
    zlc_t *w;
    CHECK(zlc_size(count)<=sizeof(arena_a.bytes));
    w=zlc_init(arena_a.bytes,sizeof(arena_a.bytes),count);CHECK(w!=NULL);return w;
}
static int read_entity(void *user,int ent,zlc_record_t *out)
{
    fake_world_t *f=(fake_world_t *)user;f->reads++;
    if(!f->alive[ent])return 0;
    memcpy(out,&f->live[ent],sizeof(*out));return 1;
}
static void move_entity(void *user,int ent,const zlc_record_t *r)
{
    fake_world_t *f=(fake_world_t *)user;
    memcpy(&f->live[ent],r,sizeof(*r));f->calls[ent]++;
    if(f->moves<(int)(sizeof(f->order)/sizeof(f->order[0])))f->order[f->moves]=ent;
    f->moves++;
}
static void reset_calls(fake_world_t *f)
{memset(f->calls,0,sizeof(f->calls));f->moves=f->reads=0;}

static void test_storage(void)
{
    zlc_t *w;size_t i;
    CHECK(zlc_size(0)==0);CHECK(zlc_size(-1)==0);CHECK(zlc_size(601)==0);
    CHECK(zlc_size(1)<zlc_size(600));CHECK(zlc_alignment()>0);
    memset(arena_a.bytes,0xa5,64);
    CHECK(zlc_init(NULL,100,1)==NULL);
    CHECK(zlc_init(arena_a.bytes,zlc_size(1)-1,1)==NULL);
    CHECK(zlc_init(arena_a.bytes,sizeof(arena_a.bytes),601)==NULL);
    if(zlc_alignment()>1)CHECK(zlc_init(arena_a.bytes+1,sizeof(arena_a.bytes)-1,1)==NULL);
    for(i=0;i<64;i++)CHECK(arena_a.bytes[i]==0xa5);
    w=world(600);CHECK(!zlc_session_active(w));CHECK(zlc_reset(w)==1);
    printf("storage: alignment=%zu, record=%zu, 600-entity arena=%zu bytes, no malloc\n",zlc_alignment(),sizeof(zlc_record_t),zlc_size(600));
}
static void test_time(void)
{
    double t=zlc_target_time(10,0.16,0.02,0.2,10);
    CHECK(near(t,9.9,1e-12));
    CHECK(near(zlc_target_time(10,2,0,0.2,10),9.8,1e-12));
    CHECK(near(zlc_target_time(9,0,0,0.2,10),9.8,1e-12));
    CHECK(near(zlc_target_time(100,0.2,0,0.2,10),9.9,1e-12));
    CHECK(zlc_target_time(10,-10,-1,0.2,10)==10);
    CHECK(zlc_target_time(1,1,1,0,10)==10);
    CHECK(zlc_target_time(1,1,1,-1,10)==10);
    CHECK(zlc_target_time(1,1,1,NAN,10)==10);
    CHECK(zlc_target_time(NAN,NAN,NAN,0.2,10)==10);
    CHECK(zlc_target_time(10,1,0,0.2,NAN)==0);
    CHECK(isfinite(zlc_target_time(-DBL_MAX,DBL_MAX,DBL_MAX,DBL_MAX,-DBL_MAX)));
    puts("target time: RTT/2 + lerp, 1s request clamped to 200ms, future/invalid timestamps checked");
}
static void test_interpolation(void)
{
    zlc_t *w=world(3);zlc_record_t a=record(0,0,0),b=record(20,4,8),out,guard;int i;
    a.angles[1]=350;a.seq_time=1;b.angles[1]=10;b.seq_time=1.2;
    for(i=0;i<3;i++){b.mins[i]=-2;b.maxs[i]=2;}
    memset(&guard,0x5a,sizeof(guard));memcpy(&out,&guard,sizeof(out));
    CHECK(!zlc_state_at(w,1,10,&out));CHECK(memcmp(&out,&guard,sizeof(out))==0);
    zlc_record(w,10,1,&a);zlc_record(w,10.2,1,&b);
    CHECK(zlc_state_at(w,1,10.1,&out));
    CHECK(near(out.origin[0],10,1e-6));CHECK(near(out.origin[1],2,1e-6));CHECK(near(out.origin[2],4,1e-6));
    CHECK(near(out.angles[1],0,1e-6));CHECK(near(out.seq_time,1.1,1e-12));
    CHECK(near(out.mins[0],-1.5,1e-6)&&near(out.maxs[2],1.5,1e-6));
    CHECK(zlc_state_at(w,1,zlc_target_time(10.2,0.2,0,0.2,10.2),&out));CHECK(near(out.origin[0],10,1e-6));
    CHECK(zlc_state_at(w,1,-100,&out)&&memcmp(&out,&a,sizeof(out))==0);
    CHECK(zlc_state_at(w,1,100,&out)&&memcmp(&out,&b,sizeof(out))==0);
    CHECK(zlc_state_at(w,1,10,&out)&&memcmp(&out,&a,sizeof(out))==0);
    memcpy(&out,&guard,sizeof(out));CHECK(!zlc_state_at(w,1,NAN,&out));CHECK(memcmp(&out,&guard,sizeof(out))==0);
    CHECK(!zlc_state_at(w,-1,10,&out));CHECK(!zlc_state_at(w,3,10,&out));
    a.angles[1]=359;b.angles[1]=1;zlc_record(w,20,2,&a);zlc_record(w,22,2,&b);
    CHECK(zlc_state_at(w,2,21,&out)&&near(out.angles[1],0,1e-6));
    printf("interpolation: 100 units/s, rewind 100ms gives x=10; 350->10 and 359->1 midpoint=0\n");
}
static void test_discontinuities(void)
{
    zlc_t *w=world(1);zlc_record_t a=record(0,0,0),b=record(1000,0,0),c=record(1100,0,0),out;
    a.seq_time=1;b.seq_time=2;c.seq_time=3;b.flags=ZLC_F_TELEPORTED;
    zlc_record(w,1,0,&a);zlc_record(w,2,0,&b);zlc_record(w,3,0,&c);
    CHECK(zlc_state_at(w,0,1.999,&out)&&memcmp(&out,&a,sizeof(out))==0);
    CHECK(zlc_state_at(w,0,2,&out)&&memcmp(&out,&b,sizeof(out))==0);
    CHECK(zlc_state_at(w,0,2.5,&out)&&out.origin[0]==1050&&out.seq_time==2.5);
    CHECK(zlc_reset(w));a=record(0,0,0);b=record(20,0,0);a.frame=2;a.seq_time=1.8;b.frame=3;b.seq_time=0;
    zlc_record(w,0,0,&a);zlc_record(w,1,0,&b);
    CHECK(zlc_state_at(w,0,0.5,&out)&&out.origin[0]==10&&out.frame==2&&out.seq_time==1.8);
    CHECK(zlc_state_at(w,0,1,&out)&&out.frame==3&&out.seq_time==0);
    CHECK(zlc_reset(w));a.frame=b.frame=1;a.seq_time=0.2;b.seq_time=0.8;b.flags=ZLC_F_ANIM_RESTARTED;
    zlc_record(w,0,0,&a);zlc_record(w,1,0,&b);
    CHECK(zlc_state_at(w,0,0.5,&out)&&out.seq_time==0.2&&out.origin[0]==10);
    CHECK(zlc_reset(w));a.seq_time=2;b.seq_time=0;b.flags=0;
    zlc_record(w,0,0,&a);zlc_record(w,1,0,&b);CHECK(zlc_state_at(w,0,0.5,&out)&&out.seq_time==2);
    puts("discontinuities: teleport has no between-location state; sequence changes/restarts do not blend phases");
}
static void test_ring_forget(void)
{
    zlc_t *w=world(2);zlc_record_t r=record(0,0,0),out;int i;
    for(i=0;i<70;i++){r.origin[0]=(float)i;zlc_record(w,(double)i,1,&r);}
    CHECK(zlc_state_at(w,1,-100,&out)&&out.origin[0]==6);
    CHECK(zlc_state_at(w,1,68.5,&out)&&out.origin[0]==68.5f);
    CHECK(zlc_state_at(w,1,100,&out)&&out.origin[0]==69);
    r.origin[0]=999;zlc_record(w,69,1,&r);CHECK(zlc_state_at(w,1,69,&out)&&out.origin[0]==999);
    r.origin[0]=1000;zlc_record(w,68,1,&r);CHECK(zlc_state_at(w,1,69,&out)&&out.origin[0]==999);
    zlc_record(w,NAN,1,&r);r.origin[0]=NAN;zlc_record(w,70,1,&r);
    CHECK(zlc_state_at(w,1,100,&out)&&out.origin[0]==999);
    zlc_forget(w,1);CHECK(!zlc_state_at(w,1,0,&out));r=record(500,0,0);
    zlc_record(w,2,1,&r);CHECK(zlc_state_at(w,1,-1000,&out)&&out.origin[0]==500);
    zlc_forget(w,-1);zlc_forget(w,2);CHECK(zlc_state_at(w,1,2,&out)&&out.origin[0]==500);
    puts("history ring: oldest of 70 frames is frame 6; duplicate replace, stale reject, forget/reuse isolation checked");
}
static void setup_entities(zlc_t *w,fake_world_t *f)
{
    int i;memset(f,0,sizeof(*f));
    for(i=0;i<504;i++) {
        zlc_record_t r=record((float)(20+i*2),i<4?0.0f:10000.0f,0);
        r.seq_time=1;zlc_record(w,1,i,&r);
        if(i<4)r.origin[1]=100;
        r.seq_time=1.2;zlc_record(w,1.2,i,&r);
        memcpy(&f->live[i],&r,sizeof(r));f->alive[i]=1;
    }
}
/* A simple independent fake-world hit: segment along +X at y=z=0. */
static int hits_axis_ray(const zlc_record_t *r)
{return r->origin[0]+r->maxs[0]>=0&&r->origin[0]+r->mins[0]<=2000&&r->origin[1]+r->mins[1]<=0&&r->origin[1]+r->maxs[1]>=0&&r->origin[2]+r->mins[2]<=0&&r->origin[2]+r->maxs[2]>=0;}

static void test_rewind_restore(void)
{
    zlc_t *w=world(600);fake_world_t f;zlc_record_t before[ZLC_MAX_ENTS],out;
    float start[3]={0,0,0},end[3]={2000,0,0};int moved[ZLC_MAX_ENTS],n,i;
    setup_entities(w,&f);memcpy(before,f.live,sizeof(before));CHECK(zlc_set_reader(w,read_entity));
    CHECK(!hits_axis_ray(&f.live[1]));
    n=zlc_rewind(w,1,start,end,0,move_entity,&f,moved,ZLC_MAX_ENTS);
    CHECK(n==3);CHECK(zlc_session_active(w));CHECK(f.moves==3);
    CHECK(moved[0]==1&&moved[1]==2&&moved[2]==3);
    for(i=1;i<4;i++){CHECK(f.live[i].origin[1]==0);CHECK(hits_axis_ray(&f.live[i]));}
    for(i=4;i<504;i++)CHECK(f.calls[i]==0);
    CHECK(f.calls[0]==0);CHECK(memcmp(&f.live[0],&before[0],sizeof(before[0]))==0);
    CHECK(zlc_rewind(w,1,start,end,0,move_entity,&f,moved,ZLC_MAX_ENTS)==-1);CHECK(f.moves==3);
    CHECK(!zlc_set_reader(w,NULL));CHECK(!zlc_reset(w));
    CHECK(!zlc_set_padding(w,5));
    out=record(-999,0,0);zlc_record(w,2,1,&out);CHECK(zlc_state_at(w,1,10,&out)&&out.origin[1]==100);
    /* Deliberately corrupt the caller's diagnostic list: internal rollback wins. */
    moved[0]=599;zlc_restore(w,move_entity,&f,moved,1);
    CHECK(!zlc_session_active(w));CHECK(f.moves==6);
    CHECK(f.order[3]==3&&f.order[4]==2&&f.order[5]==1);
    CHECK(memcmp(before,f.live,sizeof(before))==0);
    zlc_restore(w,move_entity,&f,moved,n);CHECK(f.moves==6);
    reset_calls(&f);n=zlc_rewind(w,1,start,end,0,move_entity,&f,moved,2);
    CHECK(n==-1&&f.moves==0&&!zlc_session_active(w));CHECK(memcmp(before,f.live,sizeof(before))==0);
    n=zlc_rewind(w,1,start,end,0,move_entity,&f,moved,3);CHECK(n==3);
    zlc_restore(w,NULL,NULL,NULL,0);CHECK(memcmp(before,f.live,sizeof(before))==0);
    printf("broadphase: 500 far entities untouched, 3 near entities rewound, shooter excluded; all 600 slots restored BIT-IDENTICALLY\n");
}
static void test_live_reader_and_reuse(void)
{
    zlc_t *w=world(3);fake_world_t f;zlc_record_t r=record(10,0,0),before,out;
    float start[3]={0,0,0},end[3]={100,0,0};int list[3],n;
    memset(&f,0,sizeof(f));r.seq_time=1;zlc_record(w,1,1,&r);r.origin[0]=20;r.seq_time=2;zlc_record(w,2,1,&r);
    f.live[1]=r;f.live[1].origin[0]=70;f.live[1].seq_time=9;f.live[1].flags=1234;f.alive[1]=1;
    memcpy(&before,&f.live[1],sizeof(before));CHECK(zlc_set_reader(w,read_entity));
    n=zlc_rewind(w,1,start,end,-1,move_entity,&f,list,3);CHECK(n==1&&f.live[1].origin[0]==10);
    zlc_restore(w,NULL,NULL,list,n);CHECK(memcmp(&before,&f.live[1],sizeof(before))==0);
    CHECK(zlc_state_at(w,1,2,&out)&&out.origin[0]==20); /* history unaffected by live backup */
    n=zlc_rewind(w,1,start,end,-1,move_entity,&f,list,3);CHECK(n==1);
    zlc_forget(w,1);r=record(90,40,0);r.frame=50;memcpy(&f.live[1],&r,sizeof(r));
    zlc_record(w,2.1,1,&r);CHECK(!zlc_state_at(w,1,2,&out)); /* record during session suppressed */
    zlc_restore(w,NULL,NULL,list,n);CHECK(memcmp(&r,&f.live[1],sizeof(r))==0);
    zlc_record(w,3,1,&r);CHECK(zlc_state_at(w,1,-100,&out)&&memcmp(&r,&out,sizeof(r))==0);
    CHECK(zlc_reset(w));CHECK(!zlc_state_at(w,1,3,&out));
    puts("live reader: restore uses actual live x=70, not history x=20; forget during session never resurrects deleted/reused entity");
}
static void no_collision(void *user,const float start[3],const float mins[3],const float maxs[3],const float end[3],zpm_trace_t *out)
{
    (void)user;(void)start;(void)mins;(void)maxs;
    memset(out,0,sizeof(*out));out->fraction=1;out->ent=-1;memcpy(out->endpos,end,3*sizeof(float));
}
static int empty_contents(void *user,const float point[3])
{(void)user;(void)point;return ZPM_CONTENTS_EMPTY;}
static void test_t_movement_integration(void)
{
    zlc_t *w=world(2);fake_world_t f;zpm_state_t state;zpm_cmd_t cmd;
    const zpm_params_t params={800,4,2,100,320,10};
    zlc_record_t r=record(0,0,0),before;int tick,list[2],n;double target;
    float start[3]={90,-20,0},end[3]={90,20,0};
    memset(&state,0,sizeof(state));memset(&cmd,0,sizeof(cmd));memset(&f,0,sizeof(f));
    state.movetype=ZPM_MOVETYPE_NOCLIP;cmd.msec=10;cmd.forwardmove=100;
    zlc_record(w,0,1,&r);
    for(tick=0;tick<100;tick++) {
        zpm_move(&state,&cmd,&params,no_collision,empty_contents,NULL);
        memcpy(r.origin,state.origin,sizeof(r.origin));memcpy(r.angles,state.angles,sizeof(r.angles));r.seq_time=state.time;
        zlc_record(w,state.time,1,&r);
    }
    memcpy(&f.live[1],&r,sizeof(r));memcpy(&before,&r,sizeof(r));f.alive[1]=1;CHECK(zlc_set_reader(w,read_entity));
    CHECK(near(state.origin[0],100,1e-5));CHECK(f.live[1].origin[0]+f.live[1].mins[0]>start[0]);
    target=zlc_target_time(state.time,0.2,0,0.2,state.time);
    n=zlc_rewind(w,target,start,end,-1,move_entity,&f,list,2);
    CHECK(n==1);CHECK(near(f.live[1].origin[0],90,1e-5));CHECK(near(f.live[1].seq_time,state.time-0.1,1e-12));
    zlc_restore(w,NULL,NULL,list,n);CHECK(memcmp(&before,&f.live[1],sizeof(before))==0);
    puts("T integration: unchanged zero_pmove generated 100 commands; 100ms rewind x=100->90, exact restore");
}
static void test_edge_cases(void)
{
    zlc_t *w=world(2);fake_world_t f;zlc_record_t r=record(10,2,0),out;
    float start[3]={0,0,0},end[3]={10,0,0},bad[3]={NAN,0,0};int list[2],n;
    memset(&f,0,sizeof(f));zlc_record(w,0,1,&r);
    /* 1-unit expansion includes tangent y=0 and endpoint x=10. No reader fallback. */
    n=zlc_rewind(w,0,start,end,-1,move_entity,&f,list,2);CHECK(n==1);zlc_restore(w,NULL,NULL,list,n);
    start[0]=10;n=zlc_rewind(w,0,start,start,-1,move_entity,&f,list,2);CHECK(n==1);zlc_restore(w,NULL,NULL,list,n);
    start[0]=0;r.origin[0]=100;zlc_record(w,1,1,&r);
    n=zlc_rewind(w,1,start,end,-1,move_entity,&f,list,2);CHECK(n==0&&!zlc_session_active(w));
    CHECK(zlc_rewind(w,NAN,start,end,-1,move_entity,&f,list,2)==-1);
    CHECK(zlc_rewind(w,0,bad,end,-1,move_entity,&f,list,2)==-1);
    CHECK(zlc_rewind(w,0,start,end,2,move_entity,&f,list,2)==-1);
    CHECK(zlc_rewind(w,0,start,end,-1,move_entity,&f,NULL,2)==-1);
    CHECK(zlc_rewind(w,0,start,end,-1,move_entity,&f,NULL,0)==-1);
    f.alive[1]=1;f.live[1]=r;f.live[1].origin[0]=NAN;CHECK(zlc_set_reader(w,read_entity));reset_calls(&f);
    CHECK(zlc_rewind(w,0,start,end,-1,move_entity,&f,list,2)==-1&&f.moves==0);
    f.alive[1]=0;CHECK(zlc_rewind(w,0,start,end,-1,move_entity,&f,list,2)==0);
    f.alive[1]=1;f.live[1]=record(10,0,0); /* live is near but history is too old */
    CHECK(zlc_rewind(w,10,start,end,-1,move_entity,&f,list,2)==0);
    CHECK(zlc_reset(w));CHECK(zlc_set_reader(w,NULL));r=record(10,10,0);zlc_record(w,0,1,&r);
    CHECK(zlc_rewind(w,0,start,end,-1,move_entity,&f,list,2)==0);
    CHECK(!zlc_set_padding(w,-1));CHECK(!zlc_set_padding(w,NAN));CHECK(zlc_set_padding(w,10));
    n=zlc_rewind(w,0,start,end,-1,move_entity,&f,list,2);CHECK(n==1);zlc_restore(w,NULL,NULL,list,n);
    CHECK(zlc_set_padding(w,0));CHECK(zlc_rewind(w,0,start,end,-1,move_entity,&f,list,2)==0);
    CHECK(zlc_reset(w));r=record(1,0,0);zlc_record(w,-DBL_MAX,0,&r);r.origin[0]=3;zlc_record(w,DBL_MAX,0,&r);
    CHECK(zlc_state_at(w,0,0,&out)&&out.origin[0]==2);
    puts("edge cases: tangent/zero-length segments, no extrapolation, atomic capacity/data errors, extreme finite timestamps checked");
}
static uint32_t rng(uint32_t *s){*s=*s*1664525u+1013904223u;return *s;}
static uint64_t hash_bytes(uint64_t h,const void *mem,size_t size)
{const unsigned char *p=(const unsigned char *)mem;size_t i;for(i=0;i<size;i++){h^=p[i];h*=UINT64_C(1099511628211);}return h;}
static void test_determinism(void)
{
    zlc_t *a=world(600),*b=zlc_init(arena_b.bytes,sizeof(arena_b.bytes),600);
    uint32_t seed=0x5eed1234;int tick,ent;uint64_t ha=UINT64_C(14695981039346656037),hb=ha;
    CHECK(b!=NULL);
    for(tick=0;tick<100;tick++)for(ent=0;ent<100;ent++) {
        zlc_record_t r=record((float)(rng(&seed)%2000),(float)(rng(&seed)%2000),0);
        r.angles[1]=(float)(rng(&seed)%360);r.seq_time=tick/72.0;r.flags=(tick==50)?ZLC_F_TELEPORTED:0;
        zlc_record(a,tick/72.0,ent,&r);zlc_record(b,tick/72.0,ent,&r);
    }
    for(tick=0;tick<100;tick++)for(ent=0;ent<100;ent++) {
        zlc_record_t ra,rb;double time=tick/91.0;
        CHECK(zlc_state_at(a,ent,time,&ra)&&zlc_state_at(b,ent,time,&rb));
        CHECK(memcmp(&ra,&rb,sizeof(ra))==0);
        ha=hash_bytes(ha,&ra,sizeof(ra));hb=hash_bytes(hb,&rb,sizeof(rb));
    }
    CHECK(ha==hb);printf("determinism: 10000 queries repeated BIT-IDENTICALLY; hash=%016llx\n",(unsigned long long)ha);
}
static void benchmark(void)
{
    zlc_t *w=world(600);fake_world_t f;zlc_record_t r;int tick,ent,round,n,list[600];
    float start[3]={0,0,0},end[3]={2048,0,0};clock_t begin,record_end,shot_end,worst_end;double now=0;
    memset(&f,0,sizeof(f));CHECK(zlc_set_reader(w,read_entity));
    for(tick=0;tick<64;tick++) {
        now=tick/72.0;
        for(ent=0;ent<600;ent++) {
            r=record((float)(20+ent*2),ent<3?0.0f:10000.0f,0);r.seq_time=now;
            zlc_record(w,now,ent,&r);memcpy(&f.live[ent],&r,sizeof(r));f.alive[ent]=1;
        }
    }
    begin=clock();
    for(round=0;round<1000;round++) {
        now=(64+round)/72.0;
        for(ent=0;ent<600;ent++) {f.live[ent].seq_time=now;zlc_record(w,now,ent,&f.live[ent]);}
    }
    record_end=clock();
    for(round=0;round<1000;round++) {
        n=zlc_rewind(w,now-0.1,start,end,-1,move_entity,&f,list,600);
        if(n!=3){CHECK(n==3);break;}zlc_restore(w,NULL,NULL,list,n);
    }
    shot_end=clock();
    CHECK(zlc_reset(w));
    for(ent=0;ent<600;ent++) {
        f.live[ent].origin[1]=0;zlc_record(w,now-0.2,ent,&f.live[ent]);zlc_record(w,now,ent,&f.live[ent]);
    }
    /* Keep the worst-case history as full as the normal-case history. */
    for(tick=1;tick<64;tick++)for(ent=0;ent<600;ent++)zlc_record(w,now+tick/72.0,ent,&f.live[ent]);
    now+=63/72.0;
    {
        clock_t worst_begin=clock();
        for(round=0;round<1000;round++) {
            n=zlc_rewind(w,now-0.1,start,end,-1,move_entity,&f,list,600);
            if(n!=600){CHECK(n==600);break;}zlc_restore(w,NULL,NULL,list,n);
        }
        worst_end=clock();
        CHECK(!zlc_session_active(w));
        printf("benchmark (1000-batch mean, clock quantum %.3f us): 600 records %.3f us/frame; rewind+restore (600 checked, 3 moved) %.3f us/shot; all 600 moved %.3f us/shot\n",
            1e6/CLOCKS_PER_SEC,1e6*(record_end-begin)/CLOCKS_PER_SEC/1000,
            1e6*(shot_end-record_end)/CLOCKS_PER_SEC/1000,1e6*(worst_end-worst_begin)/CLOCKS_PER_SEC/1000);
    }
}
int main(void)
{
    test_storage();test_time();test_interpolation();test_discontinuities();test_ring_forget();
    test_rewind_restore();test_live_reader_and_reuse();test_t_movement_integration();test_edge_cases();test_determinism();benchmark();
    printf("%d checks, %d failures\n",checks,failures);return failures?1:0;
}
