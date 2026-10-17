/* GPL-2.0-or-later. Quake movement extraction, not QuakeWorld/HL SDK code.
 * Source line references are to the untouched zero_src_057.zip snapshot.
 * Copyright (C) 1996-2001 id Software, 2002-2009 John Fitzgibbons and others,
 * 2010-2014 QuakeSpasm developers, 2026 Quake Zero project.
 */
#include "zero_pmove.h"
#include <math.h>
#include <string.h>

typedef float vec3[3];
typedef struct {
    zpm_state_t *s; const zpm_cmd_t *cmd; const zpm_params_t *p;
    zpm_trace_fn tr; zpm_contents_fn ct; void *user; double dt;
    const zpm_host_t *host;
} move_t;
#define DOT(a,b) ((a)[0]*(b)[0]+(a)[1]*(b)[1]+(a)[2]*(b)[2])
static void copy(const float *a,float *b) { memcpy(b,a,3*sizeof(float)); }
static void clear(float *a) { a[0]=a[1]=a[2]=0; }
static void scale(const float *a,float f,float *b) { int i; for(i=0;i<3;i++) b[i]=a[i]*f; }
static void ma(const float *a,float f,const float *b,float *c) { int i; for(i=0;i<3;i++) c[i]=a[i]+f*b[i]; }
static float length(const float *v) { return (float)sqrt(DOT(v,v)); }
static float normalize(float *v)
{
    float n=length(v),inv;
    if(n) { inv=1/n; v[0]*=inv; v[1]*=inv; v[2]*=inv; }
    return n;
}
static void cross(const float *a,const float *b,float *out)
{
    out[0]=a[1]*b[2]-a[2]*b[1]; out[1]=a[2]*b[0]-a[0]*b[2]; out[2]=a[0]*b[1]-a[1]*b[0];
}
/* mathlib.c:198 AngleVectors; preserve float intermediates and double sin/cos. */
static void angle_vectors(const float *a,float *f,float *r,float *u)
{
    float angle,sr,sp,sy,cr,cp,cy;
    angle=(float)(a[1]*(3.14159265358979323846*2/360)); sy=(float)sin(angle); cy=(float)cos(angle);
    angle=(float)(a[0]*(3.14159265358979323846*2/360)); sp=(float)sin(angle); cp=(float)cos(angle);
    angle=(float)(a[2]*(3.14159265358979323846*2/360)); sr=(float)sin(angle); cr=(float)cos(angle);
    f[0]=cp*cy; f[1]=cp*sy; f[2]=-sp;
    r[0]=(-1*sr*sp*cy+-1*cr*-sy); r[1]=(-1*sr*sp*sy+-1*cr*cy); r[2]=-1*sr*cp;
    u[0]=(cr*sp*cy+-sr*-sy); u[1]=(cr*sp*sy+-sr*cy); u[2]=cr*cp;
}
static zpm_trace_t trace(move_t *m,const float *a,const float *mins,const float *maxs,const float *b)
{
    zpm_trace_t t;
    memset(&t,0,sizeof(t)); t.fraction=1; t.ent=-1; copy(b,t.endpos);
    m->tr(m->user,a,mins,maxs,b,&t);
    return t;
}
/* sv_phys.c:194..217 ClipVelocity, STOP_EPSILON=0.1 (double literal). */
static void clip_velocity(const float *in,const float *normal,float *out)
{
    float backoff=DOT(in,normal),change; int i;
    for(i=0;i<3;i++) { change=normal[i]*backoff; out[i]=in[i]-change; if(out[i]>-0.1 && out[i]<0.1) out[i]=0; }
}
/* sv_phys.c:233..365 SV_FlyMove, same four bumps/five planes/crease ordering.
 * SV_Impact and SV_LinkEdict are deliberately owned by the host, not prediction. */
static int fly_move(move_t *m,float time,zpm_trace_t *steptrace)
{
    zpm_state_t *s=m->s;
    vec3 dir,planes[5],primal_velocity,original_velocity,new_velocity,end;
    float d,time_left=time; int bumpcount,numplanes=0,i,j,blocked=0;
    zpm_trace_t t;
    copy(s->velocity,original_velocity); copy(s->velocity,primal_velocity);
    for(bumpcount=0;bumpcount<4;bumpcount++) {
        if(!s->velocity[0]&&!s->velocity[1]&&!s->velocity[2]) break;
        for(i=0;i<3;i++) end[i]=s->origin[i]+time_left*s->velocity[i];
        t=trace(m,s->origin,s->mins,s->maxs,end);
        if(t.allsolid) { clear(s->velocity); return 3; }
        if(t.fraction>0) { copy(t.endpos,s->origin); copy(s->velocity,original_velocity); numplanes=0; }
        if(t.fraction==1) break;
        if(t.normal[2]>0.7) {
            blocked|=1;
            if(!t.nonbsp) { s->flags|=ZPM_FL_ONGROUND; s->groundent=t.ent; }
        }
        if(!t.normal[2]) { blocked|=2; if(steptrace) *steptrace=t; }
        if(m->host && m->host->impact && m->host->impact(m->user,s,&t)) break; /* SV_Impact; ent->free */
        time_left-=time_left*t.fraction;
        if(numplanes>=5) { clear(s->velocity); return 3; }
        copy(t.normal,planes[numplanes]); numplanes++;
        for(i=0;i<numplanes;i++) {
            clip_velocity(original_velocity,planes[i],new_velocity);
            for(j=0;j<numplanes;j++) if(j!=i && DOT(new_velocity,planes[j])<0) break;
            if(j==numplanes) break;
        }
        if(i!=numplanes) copy(new_velocity,s->velocity);
        else {
            if(numplanes!=2) { clear(s->velocity); return 7; }
            cross(planes[0],planes[1],dir); d=DOT(dir,s->velocity); scale(dir,d,s->velocity);
        }
        if(DOT(s->velocity,primal_velocity)<=0) { clear(s->velocity); return blocked; }
    }
    return blocked;
}
/* sv_phys.c:405 SV_PushEntity, geometric part only. */
static zpm_trace_t push_entity(move_t *m,const float *push)
{
    vec3 end; int i; zpm_trace_t t;
    for(i=0;i<3;i++) end[i]=m->s->origin[i]+push[i];
    t=trace(m,m->s->origin,m->s->mins,m->s->maxs,end); copy(t.endpos,m->s->origin);
    if(m->host) { /* SV_LinkEdict (ent, true); if (trace.ent) SV_Impact */
        if(m->host->pushed) m->host->pushed(m->user,m->s);
        if(t.hit && m->host->impact) (void)m->host->impact(m->user,m->s,&t);
    }
    return t;
}
/* sv_phys.c:627..664 SV_CheckStuck. Preserve oldorigin fallback and z/x/y search. */
static int position_solid(move_t *m)
{ zpm_trace_t t=trace(m,m->s->origin,m->s->mins,m->s->maxs,m->s->origin); return t.startsolid; }
static void check_stuck(move_t *m)
{
    zpm_state_t *s=m->s; vec3 org; int z,i,j;
    if(!position_solid(m)) { copy(s->origin,s->oldorigin); return; }
    copy(s->origin,org); copy(s->oldorigin,s->origin);
    if(!position_solid(m)) return;
    for(z=0;z<18;z++) for(i=-1;i<=1;i++) for(j=-1;j<=1;j++) {
        s->origin[0]=org[0]+i; s->origin[1]=org[1]+j; s->origin[2]=org[2]+z;
        if(!position_solid(m)) return;
    }
    copy(org,s->origin);
}
/* sv_phys.c:673..700 SV_CheckWater, called AFTER user movement intentions/QC jump. */
static int check_water(move_t *m)
{
    zpm_state_t *s=m->s; vec3 point; int cont;
    point[0]=s->origin[0]; point[1]=s->origin[1]; point[2]=s->origin[2]+s->mins[2]+1;
    s->waterlevel=0; s->watertype=ZPM_CONTENTS_EMPTY;
    cont=m->ct(m->user,point);
    if(cont<=ZPM_CONTENTS_WATER) {
        s->watertype=(float)cont; s->waterlevel=1;
        point[2]=s->origin[2]+(s->mins[2]+s->maxs[2])*0.5f; cont=m->ct(m->user,point);
        if(cont<=ZPM_CONTENTS_WATER) {
            s->waterlevel=2; point[2]=s->origin[2]+s->view_ofs[2]; cont=m->ct(m->user,point);
            if(cont<=ZPM_CONTENTS_WATER) s->waterlevel=3;
        }
    }
    return s->waterlevel>1;
}
/* sv_phys.c:710..729 SV_WallFriction. */
static void wall_friction(move_t *m,const zpm_trace_t *t)
{
    vec3 f,r,u,into,side; float d,i; int j;
    angle_vectors(m->s->angles,f,r,u); d=DOT(t->normal,f); d+=0.5;
    if(d>=0) return;
    i=DOT(t->normal,m->s->velocity); scale(t->normal,i,into);
    for(j=0;j<3;j++) side[j]=m->s->velocity[j]-into[j];
    m->s->velocity[0]=side[0]*(1+d); m->s->velocity[1]=side[1]*(1+d);
}
/* sv_phys.c:744..789 SV_TryUnstick. Do not replace its fixed 0.1 retry with dt. */
static int try_unstick(move_t *m,const float *oldvel)
{
    static const int offsets[8][2]={{2,0},{0,2},{-2,0},{0,-2},{2,2},{-2,2},{2,-2},{-2,-2}};
    vec3 oldorg,dir={0,0,0}; zpm_trace_t steptrace; int i,clip;
    copy(m->s->origin,oldorg);
    for(i=0;i<8;i++) {
        dir[0]=(float)offsets[i][0]; dir[1]=(float)offsets[i][1]; (void)push_entity(m,dir);
        m->s->velocity[0]=oldvel[0]; m->s->velocity[1]=oldvel[1]; m->s->velocity[2]=0;
        clip=fly_move(m,(float)0.1,&steptrace);
        if(fabs(oldorg[1]-m->s->origin[1])>4 || fabs(oldorg[0]-m->s->origin[0])>4) return clip;
        copy(oldorg,m->s->origin);
    }
    clear(m->s->velocity); return 7;
}
/* sv_phys.c:801..888 SV_WalkMove. Preserve legacy quirks, including the test of
 * the PLAYER's solid on the step-down path (not the hit entity's solid). */
static void walk_move(move_t *m)
{
    zpm_state_t *s=m->s; vec3 upmove={0,0,18},downmove={0,0,0};
    vec3 oldorg,oldvel,nosteporg,nostepvel; zpm_trace_t steptrace,downtrace;
    int clip,oldonground=s->flags&ZPM_FL_ONGROUND;
    memset(&steptrace,0,sizeof(steptrace));
    s->flags&=~ZPM_FL_ONGROUND; copy(s->origin,oldorg); copy(s->velocity,oldvel);
    clip=fly_move(m,(float)m->dt,&steptrace);
    if(!(clip&2) || (!oldonground && s->waterlevel==0) || s->movetype!=ZPM_MOVETYPE_WALK || (s->flags&ZPM_FL_WATERJUMP)) return;
    copy(s->origin,nosteporg); copy(s->velocity,nostepvel); copy(oldorg,s->origin);
    downmove[2]=(float)(-18+oldvel[2]*m->dt); (void)push_entity(m,upmove);
    s->velocity[0]=oldvel[0]; s->velocity[1]=oldvel[1]; s->velocity[2]=0;
    clip=fly_move(m,(float)m->dt,&steptrace);
    if(clip && fabs(oldorg[1]-s->origin[1])<0.03125 && fabs(oldorg[0]-s->origin[0])<0.03125) clip=try_unstick(m,oldvel);
    if(clip&2) wall_friction(m,&steptrace);
    downtrace=push_entity(m,downmove);
    if(downtrace.normal[2]>0.7) {
        if(s->solid==4) { s->flags|=ZPM_FL_ONGROUND; s->groundent=downtrace.ent; } /* SOLID_BSP=4 */
    } else { copy(nosteporg,s->origin); copy(nostepvel,s->velocity); }
}
/* sv_user.c:121 SV_UserFriction. The forward-edge query is a POINT trace. */
static void friction(move_t *m)
{
    float *vel=m->s->velocity; float speed,newspeed,control,fric; vec3 start,stop,zero={0,0,0}; zpm_trace_t t;
    speed=(float)sqrt(vel[0]*vel[0]+vel[1]*vel[1]); if(!speed) return;
    start[0]=stop[0]=m->s->origin[0]+vel[0]/speed*16;
    start[1]=stop[1]=m->s->origin[1]+vel[1]/speed*16;
    start[2]=m->s->origin[2]+m->s->mins[2]; stop[2]=start[2]-34;
    t=trace(m,start,zero,zero,stop);
    fric=t.fraction==1.0 ? m->p->friction*m->p->edgefriction : m->p->friction;
    control=speed<m->p->stopspeed ? m->p->stopspeed : speed;
    newspeed=(float)(speed-m->dt*control*fric); if(newspeed<0) newspeed=0; newspeed/=speed;
    vel[0]*=newspeed; vel[1]*=newspeed; vel[2]*=newspeed;
}
/* sv_user.c:168 SV_Accelerate / :185 SV_AirAccelerate; different multiply order. */
static void accelerate(move_t *m,float wishspeed,const float *wishdir)
{
    float currentspeed=DOT(m->s->velocity,wishdir),addspeed,accelspeed; int i;
    addspeed=wishspeed-currentspeed; if(addspeed<=0) return;
    accelspeed=(float)(m->p->accelerate*m->dt*wishspeed); if(accelspeed>addspeed) accelspeed=addspeed;
    for(i=0;i<3;i++) m->s->velocity[i]+=accelspeed*wishdir[i];
}
static void air_accelerate(move_t *m,float wishspeed,float *wishvel)
{
    float wishspd=normalize(wishvel),currentspeed,addspeed,accelspeed; int i;
    if(wishspd>30) wishspd=30;
    currentspeed=DOT(m->s->velocity,wishvel);
    addspeed=wishspd-currentspeed; if(addspeed<=0) return;
    accelspeed=(float)(m->p->accelerate*wishspeed*m->dt); if(accelspeed>addspeed) accelspeed=addspeed;
    for(i=0;i<3;i++) m->s->velocity[i]+=accelspeed*wishvel[i];
}
/* sv_user.c:225 SV_WaterMove. Do not replace speed-based addspeed by dot. */
static void water_move(move_t *m)
{
    vec3 f,r,u,wish; float speed,newspeed,wishspeed,addspeed,accelspeed; int i;
    angle_vectors(m->s->angles,f,r,u);
    for(i=0;i<3;i++) wish[i]=f[i]*m->cmd->forwardmove+r[i]*m->cmd->sidemove;
    if(!m->cmd->forwardmove&&!m->cmd->sidemove&&!m->cmd->upmove) wish[2]-=60;
    else wish[2]+=m->cmd->upmove;
    wishspeed=length(wish);
    if(wishspeed>m->p->maxspeed) { scale(wish,m->p->maxspeed/wishspeed,wish); wishspeed=m->p->maxspeed; }
    wishspeed=(float)(wishspeed*0.7);
    speed=length(m->s->velocity);
    if(speed) {
        newspeed=(float)(speed-m->dt*speed*m->p->friction); if(newspeed<0) newspeed=0;
        scale(m->s->velocity,newspeed/speed,m->s->velocity);
    } else newspeed=0;
    if(!wishspeed) return;
    addspeed=wishspeed-newspeed; if(addspeed<=0) return;
    normalize(wish); accelspeed=(float)(m->p->accelerate*wishspeed*m->dt); if(accelspeed>addspeed) accelspeed=addspeed;
    for(i=0;i<3;i++) m->s->velocity[i]+=accelspeed*wish[i];
}
/* sv_user.c:325 SV_AirMove. Uses BODY angles, not v_angle. */
static void air_move(move_t *m,int onground)
{
    vec3 f,r,u,wish,wishdir; float wishspeed,fmove=m->cmd->forwardmove; int i;
    angle_vectors(m->s->body_angles,f,r,u);
    if(m->s->time<m->s->teleport_time && fmove<0) fmove=0;
    for(i=0;i<3;i++) wish[i]=f[i]*fmove+r[i]*m->cmd->sidemove;
    wish[2]=m->s->movetype!=ZPM_MOVETYPE_WALK ? m->cmd->upmove : 0;
    copy(wish,wishdir); wishspeed=normalize(wishdir);
    if(wishspeed>m->p->maxspeed) { scale(wish,m->p->maxspeed/wishspeed,wish); wishspeed=m->p->maxspeed; }
    if(onground) { friction(m); accelerate(m,wishspeed,wishdir); }
    else air_accelerate(m,wishspeed,wish);
}
/* sv_user.c:380 SV_ClientThink, :207 DropPunchAngle, view.c:80 V_CalcRoll (default cvars).
 * Presentation-only idealpitch is intentionally not part of movement. */
static void client_think(move_t *m)
{
    zpm_state_t *s=m->s; vec3 f,r,u,vangle; float len,side,sign; int i,onground=s->flags&ZPM_FL_ONGROUND;
    if(s->movetype==ZPM_MOVETYPE_NONE) return;
    len=normalize(s->punchangle); len=(float)(len-10*m->dt); if(len<0) len=0; scale(s->punchangle,len,s->punchangle);
    if(s->dead) return;
    for(i=0;i<3;i++) vangle[i]=s->angles[i]+s->punchangle[i];
    angle_vectors(s->body_angles,f,r,u); side=DOT(s->velocity,r); sign=side<0 ? -1.0f : 1.0f; side=(float)fabs(side);
    side=side<200 ? side*2/200 : 2.0f;
    s->body_angles[2]=side*sign*4;
    if(!s->fixangle) { s->body_angles[0]=-vangle[0]/3; s->body_angles[1]=vangle[1]; }
    if(s->flags&ZPM_FL_WATERJUMP) {
        if(s->time>s->teleport_time || !s->waterlevel) { s->flags&=~ZPM_FL_WATERJUMP; s->teleport_time=0; }
        s->velocity[0]=s->movedir[0]; s->velocity[1]=s->movedir[1]; return;
    }
    if(s->movetype==ZPM_MOVETYPE_NOCLIP) {
        angle_vectors(s->angles,f,r,u);
        for(i=0;i<3;i++) s->velocity[i]=f[i]*m->cmd->forwardmove+r[i]*m->cmd->sidemove;
        s->velocity[2]+=m->cmd->upmove*2;
        if(length(s->velocity)>m->p->maxspeed) { normalize(s->velocity); scale(s->velocity,m->p->maxspeed,s->velocity); }
    } else if(s->waterlevel>=2) water_move(m);
    else air_move(m,onground);
}
/* Replaces ONLY stock PlayerJump + button-release bookkeeping. Other QC effects
 * (water exit detection, drowning, damage, sound, triggers, etc.) remain host-owned.
 * Called after ClientThink, before Physics_Client/CheckVelocity, just like PreThink. */
static void player_jump(move_t *m)
{
    zpm_state_t *s=m->s;
    if(s->dead || s->movetype!=ZPM_MOVETYPE_WALK || s->jump_speed_z<=0) return;
    if(!(m->cmd->buttons&ZPM_BUTTON_JUMP)) { s->flags|=ZPM_FL_JUMPRELEASED; return; }
    if(s->flags&ZPM_FL_WATERJUMP) return;
    if(s->waterlevel>=2) {
        s->velocity[2]=s->watertype==ZPM_CONTENTS_WATER ? 100.0f : s->watertype==ZPM_CONTENTS_SLIME ? 80.0f : 50.0f;
        return;
    }
    if(!(s->flags&ZPM_FL_ONGROUND) || !(s->flags&ZPM_FL_JUMPRELEASED)) return;
    s->flags&=~(ZPM_FL_JUMPRELEASED|ZPM_FL_ONGROUND);
    s->velocity[2]+=s->jump_speed_z;
}
static int valid(const zpm_state_t *s,const zpm_cmd_t *c,const zpm_params_t *p)
{
    int i;
    if(!isfinite(c->msec)||c->msec<=0||c->msec>100 || !isfinite(s->time)) return 0;
    if(!isfinite(c->forwardmove)||!isfinite(c->sidemove)||!isfinite(c->upmove) ||
       fabs(c->forwardmove)>1000000 || fabs(c->sidemove)>1000000 || fabs(c->upmove)>1000000) return 0;
    if(!isfinite(p->gravity)||!isfinite(p->friction)||!isfinite(p->edgefriction)||!isfinite(p->stopspeed)||!isfinite(p->maxspeed)||!isfinite(p->accelerate)) return 0;
    if(fabs(p->gravity)>1000000 || p->friction<0 || p->friction>10000 || p->edgefriction<0 || p->edgefriction>10000 ||
       p->stopspeed<0 || p->stopspeed>1000000 || p->maxspeed<=0 || p->maxspeed>1000000 || p->accelerate<0 || p->accelerate>10000) return 0;
    for(i=0;i<3;i++) if(!isfinite(c->angles[i])) return 0;
    return s->movetype==ZPM_MOVETYPE_WALK || s->movetype==ZPM_MOVETYPE_FLY || s->movetype==ZPM_MOVETYPE_NOCLIP || s->movetype==ZPM_MOVETYPE_NONE;
}
static void physics(move_t *m)
{
    zpm_state_t *s=m->s;
    switch(s->movetype) {
    case ZPM_MOVETYPE_WALK:
        if(!check_water(m) && !(s->flags&ZPM_FL_WATERJUMP)) s->velocity[2]=(float)(s->velocity[2]-m->p->gravity*m->dt);
        check_stuck(m); walk_move(m); break;
    case ZPM_MOVETYPE_FLY: (void)fly_move(m,(float)m->dt,NULL); break;
    case ZPM_MOVETYPE_NOCLIP: ma(s->origin,(float)m->dt,s->velocity,s->origin); break;
    default: break;
    }
}
void zpm_think(zpm_state_t *s,const zpm_cmd_t *cmd,const zpm_params_t *p,zpm_trace_fn tr,zpm_contents_fn ct,void *user,double dt)
{
    move_t m;
    if(!s||!cmd||!p||!tr||!ct) return;
    memset(&m,0,sizeof(m));
    m.s=s; m.cmd=cmd; m.p=p; m.tr=tr; m.ct=ct; m.user=user; m.dt=dt;
    copy(cmd->angles,s->angles);
    client_think(&m);
}
void zpm_physics(zpm_state_t *s,const zpm_params_t *p,zpm_trace_fn tr,zpm_contents_fn ct,void *user,double dt,const zpm_host_t *host)
{
    move_t m;
    if(!s||!p||!tr||!ct) return;
    memset(&m,0,sizeof(m));
    m.s=s; m.p=p; m.tr=tr; m.ct=ct; m.user=user; m.dt=dt; m.host=host;
    physics(&m);
}
void zpm_move(zpm_state_t *s,const zpm_cmd_t *cmd,const zpm_params_t *p,zpm_trace_fn tr,zpm_contents_fn ct,void *user)
{
    move_t m; int i;
    if(!s||!cmd||!p||!tr||!ct||!valid(s,cmd,p)) return;
    memset(&m,0,sizeof(m));
    m.s=s; m.cmd=cmd; m.p=p; m.tr=tr; m.ct=ct; m.user=user; m.dt=cmd->msec/1000.0;
    copy(cmd->angles,s->angles);
    client_think(&m); player_jump(&m);
    /* sv_phys.c:89..113, then 902..957 Physics_Client. */
    for(i=0;i<3;i++) {
        if(!isfinite(s->origin[i])) s->origin[i]=0;
        if(!isfinite(s->velocity[i])) s->velocity[i]=0;
        if(s->velocity[i]>2000) s->velocity[i]=2000; else if(s->velocity[i]<-2000) s->velocity[i]=-2000;
    }
    physics(&m);
    s->time+=m.dt;
}
