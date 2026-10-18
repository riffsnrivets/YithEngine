/* GPL-2.0-or-later. Standalone analytic fake world + original-source comparison.
 * Does not load maps, run an engine, use engine headers, or allocate memory. */
#include "zero_pmove.h"
#include "zero_pred.h"
#include "test_reference.h"
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include <time.h>

static int checks,failures;
#define CHECK(x) do {checks++;if(!(x)){printf("FAIL line %d: %s\n",__LINE__,#x);failures++;}}while(0)
static int near(float a,float b,float eps){return fabsf(a-b)<=eps;}
static const zpm_params_t params={800,4,2,100,320,10};
typedef struct {float n[3],d;} plane_t;
typedef struct {int planes,ent,nonbsp;plane_t p[6];} brush_t;
typedef struct {
    int count,water,water_type; float water_min[3],water_max[3];
    brush_t brushes[8]; unsigned traces,contents,startsolid,allsolid,point_traces;
} world_t;
static void plane(brush_t *b,float x,float y,float z,float d)
{plane_t *p=&b->p[b->planes++];p->n[0]=x;p->n[1]=y;p->n[2]=z;p->d=d;}
static void floor_world(world_t *w)
{memset(w,0,sizeof(*w));w->count=1;w->brushes[0].ent=-1;plane(&w->brushes[0],0,0,1,0);}
static void box(world_t *w,float x0,float x1,float y0,float y1,float z0,float z1,int ent)
{
    brush_t *b=&w->brushes[w->count++]; b->ent=ent;
    plane(b,-1,0,0,-x0);plane(b,1,0,0,x1);plane(b,0,-1,0,-y0);plane(b,0,1,0,y1);plane(b,0,0,-1,-z0);plane(b,0,0,1,z1);
}
static float dot(const float *a,const float *b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
/* Convex solid is intersection dot(n,p)<=d. Swept AABB by Minkowski expansion.
 * 1/32 contact bias mirrors Quake hull trace epsilon, without BSP code reuse. */
static void fake_trace(void *user,const float a[3],const float mins[3],const float maxs[3],const float b[3],zpm_trace_t *out)
{
    world_t *w=(world_t *)user; int brush,i,j;
    memset(out,0,sizeof(*out));out->fraction=1;out->ent=-1;memcpy(out->endpos,b,3*sizeof(float));
    w->traces++;if(mins[0]==maxs[0]&&mins[1]==maxs[1]&&mins[2]==maxs[2])w->point_traces++;
    for(brush=0;brush<w->count;brush++) {
        brush_t *s=&w->brushes[brush]; float enter=-1,leave=1;int face=-1,outside=0,startin=1,endin=1;
        for(i=0;i<s->planes;i++) {
            plane_t *p=&s->p[i];float offset=0,da,db,t;
            for(j=0;j<3;j++)offset+=p->n[j]*(p->n[j]>=0?mins[j]:maxs[j]);
            da=dot(p->n,a)-(p->d-offset);db=dot(p->n,b)-(p->d-offset);
            if(da>=-0.00001f)startin=0;if(db>=-0.00001f)endin=0;
            if(da>=-0.00001f&&db>=da){outside=1;break;}
            if(da>0&&db>0){outside=1;break;}
            if(da==db)continue;
            if(da>db) {
                t=(da-0.03125f)/(da-db);if(t<0)t=0;
                if(t>enter){enter=t;face=i;}
            } else {t=(da+0.03125f)/(da-db);if(t<leave)leave=t;}
        }
        if(startin&&!outside){out->startsolid=1;if(endin)out->allsolid=1;}
        if(outside||startin||face<0||enter>leave||enter<0||enter>=out->fraction)continue;
        out->fraction=enter;out->ent=s->ent;out->nonbsp=s->nonbsp;
        memcpy(out->normal,s->p[face].n,sizeof(out->normal));
        for(j=0;j<3;j++)out->endpos[j]=a[j]+enter*(b[j]-a[j]);
    }
    if(out->startsolid)w->startsolid++;if(out->allsolid)w->allsolid++;
}
static int fake_contents(void *user,const float p[3])
{
    world_t *w=(world_t *)user;int i;
    w->contents++;
    if(w->water){for(i=0;i<3;i++)if(p[i]<w->water_min[i]||p[i]>w->water_max[i])break;if(i==3)return w->water_type;}
    return ZPM_CONTENTS_EMPTY;
}
static zpm_state_t state(void)
{
    zpm_state_t s;memset(&s,0,sizeof(s));s.origin[2]=24;s.mins[0]=s.mins[1]=-16;s.mins[2]=-24;
    s.maxs[0]=s.maxs[1]=16;s.maxs[2]=32;s.view_ofs[2]=22;s.flags=ZPM_FL_ONGROUND|ZPM_FL_JUMPRELEASED;
    s.movetype=ZPM_MOVETYPE_WALK;s.watertype=ZPM_CONTENTS_EMPTY;s.jump_speed_z=270;s.solid=3;s.groundent=-1;
    memcpy(s.oldorigin,s.origin,sizeof(s.origin));return s;
}
static zpm_cmd_t command(float forward,float side,float msec)
{zpm_cmd_t c;memset(&c,0,sizeof(c));c.forwardmove=forward;c.sidemove=side;c.msec=msec;return c;}
static void move(zpm_state_t *s,const zpm_cmd_t *c,world_t *w)
{zpm_move(s,c,&params,fake_trace,fake_contents,w);}
static uint32_t random32(uint32_t *s){*s=*s*1664525u+1013904223u;return *s;}
static uint64_t hash_state(const zpm_state_t *s)
{
    /* Object bytes are deterministic here: all test states start zeroed and
     * copies preserve padding. This hash is not a persistent/wire format. */
    const unsigned char *p=(const unsigned char *)s;size_t i;uint64_t h=UINT64_C(14695981039346656037);
    for(i=0;i<sizeof(*s);i++){h^=p[i];h*=UINT64_C(1099511628211);}return h;
}

static void test_flat(void)
{
    world_t w;zpm_state_t s=state();zpm_cmd_t c=command(320,0,10);int i;
    floor_world(&w);
    move(&s,&c,&w);CHECK(near(s.velocity[0],32,1e-6f));CHECK(near(s.origin[0],0.32f,1e-6f));
    move(&s,&c,&w);CHECK(near(s.velocity[0],60,1e-6f));CHECK(near(s.origin[0],0.92f,1e-6f));
    move(&s,&c,&w);CHECK(near(s.velocity[0],88,1e-6f));CHECK(near(s.origin[0],1.8f,1e-6f));
    for(i=0;i<100;i++)move(&s,&c,&w);CHECK(s.velocity[0]==320);
    c.forwardmove=0;for(i=0;i<200;i++)move(&s,&c,&w);CHECK(s.velocity[0]==0&&s.velocity[1]==0);
    CHECK(w.point_traces>0);puts("flat: 32,60,88 units/s; x=.32,.92,1.80; reaches 320 then stops");
}
static void test_steps_wall(void)
{
    world_t w;zpm_state_t s;zpm_cmd_t c=command(320,0,10);int i;
    floor_world(&w);box(&w,64,128,-256,256,-100,16,7);s=state();
    for(i=0;i<35;i++)move(&s,&c,&w);
    CHECK(s.origin[0]>64);CHECK(near(s.origin[2],40.03125f,0.04f));
    printf("step16: x=%.6f z=%.6f\n",s.origin[0],s.origin[2]);
    floor_world(&w);box(&w,64,128,-256,256,-100,24,8);s=state();
    for(i=0;i<100;i++)move(&s,&c,&w);CHECK(s.origin[0]<48.01f);CHECK(s.origin[2]<24.1f);
    printf("step24: x=%.6f z=%.6f (blocked)\n",s.origin[0],s.origin[2]);
    floor_world(&w);box(&w,64,256,-2048,2048,-128,256,9);s=state();c=command(320,-320,10);
    for(i=0;i<100;i++)move(&s,&c,&w);
    CHECK(s.origin[0]<48.01f&&s.origin[1]>50&&s.velocity[1]>0);
    printf("wall: x=%.6f y=%.6f vy=%.6f (slides)\n",s.origin[0],s.origin[1],s.velocity[1]);
}
static void test_jump(void)
{
    world_t w;zpm_state_t s=state();zpm_cmd_t c=command(0,0,1);float peak=s.origin[2];int i;double expected;
    floor_world(&w);c.buttons=ZPM_BUTTON_JUMP;
    for(i=0;i<700;i++){move(&s,&c,&w);if(s.origin[2]>peak)peak=s.origin[2];}
    expected=270.0*270.0/(2*800.0);
    CHECK(fabs((peak-24)-expected)<0.2);CHECK(!(s.flags&ZPM_FL_JUMPRELEASED));
    CHECK(s.origin[2]<24.1f); /* held jump must not auto-repeat after landing */
    c.buttons=0;move(&s,&c,&w);CHECK(s.flags&ZPM_FL_JUMPRELEASED);
    c.buttons=ZPM_BUTTON_JUMP;move(&s,&c,&w);CHECK(s.velocity[2]>260);
    printf("jump: rise=%.6f; continuous=%.6f; explicit-Euler dt=1ms\n",peak-24,expected);
}
static void ramp_world(world_t *w)
{memset(w,0,sizeof(*w));w->count=1;w->brushes[0].ent=-1;plane(&w->brushes[0],-0.7071067811865475f,0,0.7071067811865475f,0);}
static void test_ramp(void)
{
    world_t w,a;zpm_state_t s=state(),ref;zpm_cmd_t c=command(0,0,10);int i;
    ramp_world(&w);a=w;s.origin[2]=40;memcpy(s.oldorigin,s.origin,sizeof(s.origin));ref=s;
    for(i=0;i<100;i++){move(&s,&c,&w);reference_move(&ref,&c,&params,fake_trace,fake_contents,&a);}
    CHECK(memcmp(&s,&ref,sizeof(s))==0);CHECK(s.flags&ZPM_FL_ONGROUND);
    CHECK(s.origin[0]==0&&s.origin[2]==40);
    printf("ramp45: exact-contact rest x=%.6f z=%.6f in 1s; original and port BIT-IDENTICAL\n",s.origin[0],s.origin[2]);
    /* Also test a realistic trace-epsilon separation without inventing a new
     * slope-stop rule absent from SV_WalkMove. Observe and document source drift. */
    ramp_world(&w);a=w;s=state();s.origin[2]=40.05f;memcpy(s.oldorigin,s.origin,sizeof(s.origin));ref=s;
    for(i=0;i<100;i++){move(&s,&c,&w);reference_move(&ref,&c,&params,fake_trace,fake_contents,&a);}
    CHECK(memcmp(&s,&ref,sizeof(s))==0);CHECK(s.flags&ZPM_FL_ONGROUND);
    printf("ramp45: contact-gap rest x=%.6f z=%.6f in 1s; original and port BIT-IDENTICAL\n",s.origin[0],s.origin[2]);
}
static void water_world(world_t *w)
{
    int i;floor_world(w);w->water=1;w->water_type=ZPM_CONTENTS_WATER;
    for(i=0;i<3;i++){w->water_min[i]=-10000;w->water_max[i]=10000;}
    w->water_min[2]=-1;w->water_max[2]=100;
}
static void test_modes_water(void)
{
    world_t w;zpm_state_t s=state(),saved;zpm_cmd_t c=command(320,0,10);int i;
    water_world(&w);s.waterlevel=3;s.watertype=ZPM_CONTENTS_WATER;
    for(i=0;i<100;i++)move(&s,&c,&w);CHECK(near(s.velocity[0],224,0.001f));CHECK(s.waterlevel==3);
    c=command(0,0,10);s.origin[2]=60;s.velocity[0]=s.velocity[2]=0;move(&s,&c,&w);CHECK(s.velocity[2]<0);
    c.buttons=ZPM_BUTTON_JUMP;move(&s,&c,&w);CHECK(s.velocity[2]==100);
    w.water_type=ZPM_CONTENTS_SLIME;s.watertype=ZPM_CONTENTS_SLIME;move(&s,&c,&w);CHECK(s.velocity[2]==80);
    w.water_type=ZPM_CONTENTS_LAVA;s.watertype=ZPM_CONTENTS_LAVA;move(&s,&c,&w);CHECK(s.velocity[2]==50);
    floor_world(&w);s=state();s.movetype=ZPM_MOVETYPE_NOCLIP;c=command(320,0,10);c.angles[0]=-90;
    move(&s,&c,&w);CHECK(s.origin[2]>27.1f);CHECK(w.traces==0);
    s=state();s.movetype=ZPM_MOVETYPE_FLY;s.flags=0;c=command(320,0,10);move(&s,&c,&w);CHECK(s.velocity[2]==0);
    s=state();s.movetype=ZPM_MOVETYPE_NONE;saved=s;move(&s,&c,&w);CHECK(s.origin[0]==saved.origin[0]);CHECK(s.time>saved.time);
    puts("water/modes: water 224, idle sink, water/slime/lava jump 100/80/50, noclip/fly/none checked");
}
static void test_edge_stuck(void)
{
    world_t w,wref;zpm_state_t a=state(),b;zpm_cmd_t c=command(0,0,10);
    memset(&w,0,sizeof(w));box(&w,-100,0,-100,100,-100,0,-1);
    a.origin[0]=-8;a.velocity[0]=320;memcpy(a.oldorigin,a.origin,sizeof(a.origin));b=a;wref=w;
    move(&a,&c,&w);reference_move(&b,&c,&params,fake_trace,fake_contents,&wref);
    CHECK(near(a.velocity[0],294.4f,0.0001f));CHECK(memcmp(&a,&b,sizeof(a))==0);
    floor_world(&w);box(&w,-8,8,-8,8,0,64,3);a=state();a.oldorigin[0]=-64;b=a;wref=w;
    move(&a,&c,&w);reference_move(&b,&c,&params,fake_trace,fake_contents,&wref);
    CHECK(a.origin[0]==-64);CHECK(w.startsolid>0);CHECK(memcmp(&a,&b,sizeof(a))==0);
    memset(&w,0,sizeof(w));box(&w,-1000,1000,-1000,1000,-1000,1000,4);a=state();b=a;wref=w;
    move(&a,&c,&w);reference_move(&b,&c,&params,fake_trace,fake_contents,&wref);
    CHECK(w.allsolid>0);CHECK(a.velocity[0]==0&&a.velocity[1]==0&&a.velocity[2]==0);CHECK(memcmp(&a,&b,sizeof(a))==0);
    floor_world(&w);w.brushes[0].nonbsp=1;w.brushes[0].ent=42;a=state();a.flags=0;a.origin[2]=25;a.velocity[2]=-100;b=a;wref=w;
    move(&a,&c,&w);reference_move(&b,&c,&params,fake_trace,fake_contents,&wref);
    CHECK(!(a.flags&ZPM_FL_ONGROUND));CHECK(memcmp(&a,&b,sizeof(a))==0);
    puts("edge/stuck: edge friction 294.4, oldorigin recovery, allsolid stop, non-BSP floor parity checked");
}
static void print_difference(const zpm_state_t *a,const zpm_state_t *b,int scenario,int tick)
{
    const unsigned char *x=(const unsigned char *)a,*y=(const unsigned char *)b;size_t i;
    printf("REFERENCE MISMATCH world=%d tick=%d\n",scenario,tick);
    for(i=0;i<sizeof(*a);i++)if(x[i]!=y[i]){printf("first byte difference offset=%zu (%u vs %u)\n",i,(unsigned)x[i],(unsigned)y[i]);break;}
    printf("origin %.9g %.9g %.9g vs %.9g %.9g %.9g\n",a->origin[0],a->origin[1],a->origin[2],b->origin[0],b->origin[1],b->origin[2]);
    printf("vel %.9g %.9g %.9g vs %.9g %.9g %.9g\n",a->velocity[0],a->velocity[1],a->velocity[2],b->velocity[0],b->velocity[1],b->velocity[2]);
}
static void test_original_parity(void)
{
    int scenario,tick,total=0;uint32_t seed=0x4b1d1234u;
    for(scenario=0;scenario<10;scenario++) {
        world_t w,wref;zpm_state_t a=state(),b;zpm_cmd_t c;
        floor_world(&w);
        if(scenario==1)box(&w,64,256,-256,256,-100,16,7);
        if(scenario==2)box(&w,64,256,-256,256,-100,24,7);
        if(scenario==3)box(&w,64,256,-2048,2048,-100,300,7);
        if(scenario==4){ramp_world(&w);a.origin[2]=40;memcpy(a.oldorigin,a.origin,sizeof(a.origin));}
        if(scenario==5){water_world(&w);a.waterlevel=3;a.watertype=ZPM_CONTENTS_WATER;}
        if(scenario==6)a.movetype=ZPM_MOVETYPE_NOCLIP;
        if(scenario==7){a.movetype=ZPM_MOVETYPE_FLY;a.flags=0;}
        if(scenario==8){a.flags|=ZPM_FL_WATERJUMP;a.waterlevel=2;a.teleport_time=0.3f;a.movedir[0]=50;a.movedir[1]=30;water_world(&w);}
        if(scenario==9){a.teleport_time=0.5f;a.punchangle[0]=20;a.punchangle[1]=10;}
        wref=w;b=a;
        for(tick=0;tick<1000;tick++) {
            static const float milliseconds[6]={1,8,10,16,20,50};
            c=command((float)((int)(random32(&seed)%641)-320),(float)((int)(random32(&seed)%641)-320),milliseconds[random32(&seed)%6]);
            c.angles[0]=(float)((int)(random32(&seed)%91)-45);c.angles[1]=(float)(random32(&seed)%360);c.angles[2]=(float)(random32(&seed)%7);
            c.upmove=(float)((int)(random32(&seed)%201)-100);c.buttons=(random32(&seed)&31)==0?ZPM_BUTTON_JUMP:0;
            move(&a,&c,&w);reference_move(&b,&c,&params,fake_trace,fake_contents,&wref);
            if(memcmp(&a,&b,sizeof(a))){print_difference(&a,&b,scenario,tick);CHECK(0);return;}
            total++;
        }
    }
    CHECK(total==10000);printf("original-source parity: %d command states BIT-IDENTICAL across 10 worlds/modes\n",total);
}

static void test_prediction(void)
{
    world_t w;zpred_t p;zpm_state_t server=state(),snapshots[101],pred;zpm_cmd_t c;int i;
    floor_world(&w);zpred_init(&p);snapshots[0]=server;zpred_ack(&p,0,&server);
    for(i=1;i<=100;i++) {
        c=command(i<60?320.0f:0,(i%13)<6?80.0f:-80.0f,10);c.angles[1]=(float)(i%15);
        if(i==30)c.buttons=ZPM_BUTTON_JUMP;
        CHECK(zpred_push_cmd(&p,&c)==(unsigned)i);move(&server,&c,&w);snapshots[i]=server;
        if(i>=5)zpred_ack(&p,(unsigned)(i-5),&snapshots[i-5]);
        zpred_predict(&p,&params,fake_trace,fake_contents,&w,&pred);CHECK(memcmp(&server,&pred,sizeof(pred))==0);
    }
    zpred_ack(&p,100,&server);zpred_predict(&p,&params,fake_trace,fake_contents,&w,&pred);CHECK(memcmp(&server,&pred,sizeof(pred))==0);
    zpred_ack(&p,99,&snapshots[99]);zpred_ack(&p,101,&snapshots[99]);CHECK(p.ack==100);
    printf("prediction: 100 commands, 5-command delayed ACK, exact match after EVERY command; hash=%016llx\n",(unsigned long long)hash_state(&pred));
}
static void test_smoothing(void)
{
    world_t w;zpred_t p;zpm_state_t s=state(),out,corrected;zpm_cmd_t c=command(0,0,10);float render[3];
    floor_world(&w);s.movetype=ZPM_MOVETYPE_NONE;zpred_init(&p);zpred_ack(&p,0,&s);zpred_push_cmd(&p,&c);
    zpred_predict(&p,&params,fake_trace,fake_contents,&w,&out);zpred_smoothed_origin(&p,1,render);CHECK(render[0]==0);
    corrected=out;corrected.origin[0]=10;zpred_ack(&p,1,&corrected);zpred_predict(&p,&params,fake_trace,fake_contents,&w,&out);
    CHECK(out.origin[0]==10);zpred_smoothed_origin(&p,1,render);CHECK(render[0]==0);
    zpred_smoothed_origin(&p,1.05,render);CHECK(near(render[0],5,0.00001f));
    zpred_smoothed_origin(&p,1.1,render);CHECK(near(render[0],10,0.00001f));
    zpred_push_cmd(&p,&c);zpred_predict(&p,&params,fake_trace,fake_contents,&w,&out);
    corrected=out;corrected.origin[0]+=100;zpred_ack(&p,2,&corrected);zpred_predict(&p,&params,fake_trace,fake_contents,&w,&out);
    zpred_smoothed_origin(&p,1.1,render);CHECK(render[0]==110);
    zpred_smoothed_origin(&p,0.5,render);CHECK(render[0]==110);
    puts("smoothing: +10 correction displays 0 -> 5 -> 10 over 100ms; +100 snaps immediately");
}
static void test_ring(void)
{
    world_t w;zpred_t p;zpm_state_t s=state(),out,checkpoint;zpm_cmd_t c=command(320,0,10);unsigned i;
    floor_world(&w);zpred_init(&p);zpred_ack(&p,0,&s);checkpoint=s;
    for(i=1;i<=ZPRED_CMDS+1;i++){zpred_push_cmd(&p,&c);move(&checkpoint,&c,&w);}
    zpred_predict(&p,&params,fake_trace,fake_contents,&w,&out);CHECK(p.disabled&&memcmp(&s,&out,sizeof(s))==0);
    /* Oldest retained is 2: ack 1 is sufficient to replay 2..65. */
    move(&s,&c,&w);zpred_ack(&p,1,&s);zpred_predict(&p,&params,fake_trace,fake_contents,&w,&out);
    CHECK(!p.disabled&&memcmp(&checkpoint,&out,sizeof(out))==0);
    zpred_init(&p);s=state();zpred_ack(&p,0,&s);p.latest=p.ack=UINT_MAX-2;
    for(i=0;i<5;i++){unsigned seq=zpred_push_cmd(&p,&c);move(&s,&c,&w);zpred_ack(&p,seq,&s);zpred_predict(&p,&params,fake_trace,fake_contents,&w,&out);CHECK(memcmp(&s,&out,sizeof(s))==0);}
    CHECK(p.ack==2);puts("ring: overflow falls back to authoritative state, recovers without gaps; uint32 sequence wrap checked");
}
static void test_repeat_and_bench(void)
{
    world_t w;zpm_state_t first=state(),second=state(),bench;zpm_cmd_t c=command(320,-100,10);clock_t begin,end;int i,round;
    floor_world(&w);for(i=0;i<1000;i++)move(&first,&c,&w);
    floor_world(&w);for(i=0;i<1000;i++)move(&second,&c,&w);CHECK(memcmp(&first,&second,sizeof(first))==0);
    begin=clock();for(round=0;round<100;round++){bench=state();for(i=0;i<1000;i++)move(&bench,&c,&w);}end=clock();
    CHECK(isfinite(bench.origin[0]));
    printf("determinism: hash=%016llx repeated exactly; 1000 moves %.3f ms = %.3f us/move (100-batch mean; clock quantum %.3f us)\n",
        (unsigned long long)hash_state(&first),1000.0*(end-begin)/CLOCKS_PER_SEC/100,1e6*(end-begin)/CLOCKS_PER_SEC/100000,1e6/CLOCKS_PER_SEC);
    first=state();second=first;c.msec=0;move(&first,&c,&w);CHECK(memcmp(&first,&second,sizeof(first))==0);
    c.msec=NAN;move(&first,&c,&w);CHECK(memcmp(&first,&second,sizeof(first))==0);
    printf("sizes: state=%zu cmd=%zu prediction=%zu bytes; malloc-free production path\n",sizeof(zpm_state_t),sizeof(zpm_cmd_t),sizeof(zpred_t));
}
int main(void)
{
    test_flat();test_steps_wall();test_jump();test_ramp();test_modes_water();test_edge_stuck();test_original_parity();
    test_prediction();test_smoothing();test_ring();test_repeat_and_bench();
    printf("%d checks, %d failures\n",checks,failures);return failures?1:0;
}
