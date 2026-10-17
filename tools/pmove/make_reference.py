"""Extract original GPL Quake functions without editing reference/ files.
The generated test-only shim has no renderer, network, VM, engine executable,
or production movement calls. Only traces/contents go to the fake world.
"""
from pathlib import Path
import re
import hashlib
import json

root = Path(__file__).resolve().parent
functions = {
    "mathlib.c": ["AngleVectors", "VectorLength", "VectorNormalize", "VectorScale", "VectorMA", "CrossProduct"],
    "view.c": ["V_CalcRoll"],
    "sv_user.c": ["SV_UserFriction", "SV_Accelerate", "SV_AirAccelerate", "DropPunchAngle", "SV_WaterMove", "SV_WaterJump", "SV_NoclipMove", "SV_AirMove", "SV_ClientThink"],
    "sv_phys.c": ["SV_CheckVelocity", "ClipVelocity", "SV_FlyMove", "SV_AddGravity", "SV_PushEntity", "SV_CheckStuck", "SV_CheckWater", "SV_WallFriction", "SV_TryUnstick", "SV_WalkMove", "SV_Physics_Client"],
}

def extract(text, name):
    match = re.search(r"(?m)^(?:int|void|float|qboolean|trace_t|vec_t)\s+" + name + r"\s*\([^;{}]*\)\s*\{", text)
    if not match:
        raise ValueError(name)
    start, pos = match.start(), match.end()
    depth = 1
    # All extracted functions have balanced comment braces; strip comments for
    # brace counting while retaining their byte positions in the source.
    scrub = re.sub(r'/\*.*?\*/|//[^\n]*|"(?:\\.|[^"\\])*"', lambda m: ' ' * len(m[0]), text, flags=re.S)
    while depth:
        depth += (scrub[pos] == '{') - (scrub[pos] == '}')
        pos += 1
    return text[start:pos], text.count('\n', 0, start) + 1

prefix = r'''
/* TEST ONLY. GPL-2.0-or-later, id Software/QuakeSpasm/Zero contributors.
 * Original function bodies extracted verbatim from zero_src_057.zip.
 * Stubbed engine boundary: no VM, no engine executable or rendering. */
#include "test_reference.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
typedef float vec3_t[3]; typedef float vec_t; typedef int qboolean;
#define true 1
#define false 0
#define M_PI 3.14159265358979323846
#define PITCH 0
#define YAW 1
#define ROLL 2
#define STOP_EPSILON 0.1
#define MAX_CLIP_PLANES 5
#define STEPSIZE 18
#define FL_ONGROUND 512
#define FL_WATERJUMP 2048
#define FL_JUMPRELEASED 4096
#define SOLID_NOT 0
#define SOLID_TRIGGER 1
#define SOLID_BBOX 2
#define SOLID_SLIDEBOX 3
#define SOLID_BSP 4
#define MOVETYPE_NONE 0
#define MOVETYPE_WALK 3
#define MOVETYPE_FLY 5
#define MOVETYPE_NOCLIP 8
#define MOVETYPE_TOSS 6
#define MOVETYPE_BOUNCE 10
#define MOVETYPE_GIB 11
#define MOVETYPE_FLYMISSILE 9
#define MOVE_NORMAL 0
#define MOVE_NOMONSTERS 1
#define MOVE_MISSILE 2
#define CONTENTS_EMPTY -1
#define CONTENTS_WATER -3
#define IS_NAN(x) (!isfinite(x))
#define VectorCopy(a,b) memcpy((b),(a),sizeof(vec3_t))
#define VectorSubtract(a,b,c) do {int vi;for(vi=0;vi<3;vi++) (c)[vi]=(a)[vi]-(b)[vi];}while(0)
#define VectorAdd(a,b,c) do {int vi;for(vi=0;vi<3;vi++) (c)[vi]=(a)[vi]+(b)[vi];}while(0)
#define DotProduct(a,b) ((a)[0]*(b)[0]+(a)[1]*(b)[1]+(a)[2]*(b)[2])
static vec3_t vec3_origin;
typedef struct {float value;} cvar_t;
typedef struct {float _float;} eval_t;
typedef struct {
    vec3_t origin,velocity,angles,v_angle,mins,maxs,oldorigin,movedir,view_ofs,punchangle;
    float flags,movetype,teleport_time,waterlevel,watertype,solid,groundentity,health,fixangle;
    int classname;
} entvars_t;
typedef struct { entvars_t v; int free,id; } edict_t;
typedef struct {float fraction;vec3_t endpos;struct{vec3_t normal;}plane;int startsolid,allsolid;edict_t *ent;} trace_t;
typedef struct {zpm_cmd_t cmd;int active;} client_t;
static edict_t player,world,other;
static edict_t *sv_player=&player;
static client_t client,*host_client=&client;
static struct {client_t *clients;} svs={&client};
static struct {double time;edict_t *edicts;} sv;
static struct {double time;int self;} globals,*pr_global_struct=&globals;
static double host_frametime;
static vec3_t forward,right,up;
static float *origin,*velocity,*angles;
static qboolean onground;
static zpm_cmd_t cmd;
static cvar_t sv_friction,sv_edgefriction,sv_stopspeed,sv_maxspeed,sv_accelerate,sv_gravity;
static cvar_t sv_maxvelocity={2000},sv_nostep={0},sv_altnoclip={1},cl_rollangle={2},cl_rollspeed={200};
static zpm_trace_fn world_trace;static zpm_contents_fn world_contents;static void *world_user;
static float jump_impulse;
#define EDICT_TO_PROG(e) ((e)->id)
#define Con_Printf(...) ((void)0)
#define Con_DPrintf(...) ((void)0)
#define PR_GetString(x) ""
#define Sys_Error(...) abort()
static eval_t *GetEdictFieldValue(edict_t *e,const char *name){(void)e;(void)name;return NULL;}
static void SV_Impact(edict_t *a,edict_t *b){(void)a;(void)b;}
static void SV_LinkEdict(edict_t *e,int touch){(void)e;(void)touch;}
static int SV_RunThink(edict_t *e){(void)e;return 1;}
static void SV_Physics_Toss(edict_t *e){(void)e;abort();}
static int SV_PointContents(float *point){return world_contents(world_user,point);}
static trace_t SV_Move(const float *a,const float *mins,const float *maxs,const float *b,int type,edict_t *e){
    zpm_trace_t q;trace_t t;(void)type;(void)e;
    memset(&q,0,sizeof(q));q.fraction=1;q.ent=-1;memcpy(q.endpos,b,sizeof(vec3_t));
    world_trace(world_user,a,mins,maxs,b,&q);
    memset(&t,0,sizeof(t));t.fraction=q.fraction;t.startsolid=q.startsolid;t.allsolid=q.allsolid;
    memcpy(t.endpos,q.endpos,sizeof(vec3_t));memcpy(t.plane.normal,q.normal,sizeof(vec3_t));
    other.id=q.ent;other.v.solid=q.nonbsp?SOLID_BBOX:SOLID_BSP;
    world.id=-1;world.v.solid=SOLID_BSP;
    t.ent=q.ent==-1?&world:&other;return t;
}
static edict_t *SV_TestEntityPosition(edict_t *e){trace_t t=SV_Move(e->v.origin,e->v.mins,e->v.maxs,e->v.origin,0,e);return t.startsolid?&world:NULL;}
#define ZEV_PLAYER_PRETHINK 1
#define ZEV_PLAYER_POSTTHINK 2
/* Test profile's injected PlayerPreThink, replacing only stock jump bookkeeping. */
static void ZG_Event(int event,edict_t *e,edict_t *other_entity){
    int flags=(int)e->v.flags;(void)other_entity;
    if(event!=ZEV_PLAYER_PRETHINK||e->v.health<=0||e->v.movetype!=MOVETYPE_WALK||jump_impulse<=0)return;
    if(!(host_client->cmd.buttons&2)){e->v.flags=(float)(flags|FL_JUMPRELEASED);return;}
    if(flags&FL_WATERJUMP)return;
    if(e->v.waterlevel>=2){e->v.velocity[2]=e->v.watertype==-3?100:e->v.watertype==-4?80:50;return;}
    if((flags&FL_ONGROUND)&&(flags&FL_JUMPRELEASED)){
        e->v.flags=(float)(flags&~(FL_ONGROUND|FL_JUMPRELEASED));e->v.velocity[2]+=jump_impulse;
    }
}
'''

suffix = r'''
void reference_move(zpm_state_t *s,const zpm_cmd_t *input,const zpm_params_t *p,zpm_trace_fn tr,zpm_contents_fn ct,void *user){
    entvars_t *v=&player.v;
    memset(&player,0,sizeof(player));player.id=1;client.active=1;client.cmd=*input;
    world_trace=tr;world_contents=ct;world_user=user;jump_impulse=s->jump_speed_z;
    sv.edicts=&world;sv.time=s->time;host_frametime=input->msec/1000.0;
    sv_friction.value=p->friction;sv_edgefriction.value=p->edgefriction;sv_stopspeed.value=p->stopspeed;
    sv_maxspeed.value=p->maxspeed;sv_accelerate.value=p->accelerate;sv_gravity.value=p->gravity;
    memcpy(v->origin,s->origin,sizeof(vec3_t));memcpy(v->velocity,s->velocity,sizeof(vec3_t));
    memcpy(v->angles,s->body_angles,sizeof(vec3_t));memcpy(v->v_angle,input->angles,sizeof(vec3_t));
    memcpy(v->mins,s->mins,sizeof(vec3_t));memcpy(v->maxs,s->maxs,sizeof(vec3_t));
    memcpy(v->oldorigin,s->oldorigin,sizeof(vec3_t));memcpy(v->movedir,s->movedir,sizeof(vec3_t));
    memcpy(v->view_ofs,s->view_ofs,sizeof(vec3_t));memcpy(v->punchangle,s->punchangle,sizeof(vec3_t));
    v->flags=(float)s->flags;v->movetype=(float)s->movetype;v->teleport_time=s->teleport_time;
    v->waterlevel=s->waterlevel;v->watertype=s->watertype;v->solid=(float)s->solid;v->groundentity=(float)s->groundent;
    v->fixangle=(float)s->fixangle;v->health=s->dead?0:100;
    SV_ClientThink();SV_Physics_Client(&player,1);
    memcpy(s->origin,v->origin,sizeof(vec3_t));memcpy(s->velocity,v->velocity,sizeof(vec3_t));
    memcpy(s->body_angles,v->angles,sizeof(vec3_t));memcpy(s->angles,v->v_angle,sizeof(vec3_t));
    memcpy(s->oldorigin,v->oldorigin,sizeof(vec3_t));memcpy(s->punchangle,v->punchangle,sizeof(vec3_t));
    s->flags=(int)v->flags;s->teleport_time=v->teleport_time;s->waterlevel=v->waterlevel;s->watertype=v->watertype;
    s->groundent=(int)v->groundentity;s->time+=host_frametime;
}
'''

chunks, manifest = [prefix], {}
for filename, names in functions.items():
    path = root / 'reference' / 'Quake' / filename
    text = path.read_text(encoding='utf-8-sig')
    manifest[filename] = dict(sha256=hashlib.sha256(path.read_bytes()).hexdigest(), functions={})
    for name in names:
        body, line = extract(text, name)
        chunks += [f'\n/* VERBATIM: {filename}:{line} {name} */\n', body, '\n']
        manifest[filename]['functions'][name] = line
chunks.append(suffix)
(root / 'test_reference.c').write_text(''.join(chunks), encoding='utf-8')
(root / 'reference_manifest.json').write_text(json.dumps(manifest, indent=2), encoding='utf-8')
print('Extracted', sum(len(names) for names in functions.values()), 'original functions; reference/ unchanged.')
