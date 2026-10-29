/* Zero: surface decals, independently implemented; no Half-Life SDK code.
 * Copyright (C) 2026 Quake Zero project. GPL version 2 or later.
 * Fixed pools, one RGBA atlas, one ordered triangle draw per view.
 */
#include "quakedef.h"
#include "glquake.h"
#include "zero.h"
#include "image.h"

#define ZD_MAX 512
#define ZD_VERTS 72 /* 24 clipped triangles per mark; overflow rejects the mark */
#define ZD_PENDING 128
#define ZD_ATLAS_W 256
#define ZD_ATLAS_H 64
#define ZD_BIAS 0.04f

cvar_t z_decals = {"z_decals", "256", CVAR_ARCHIVE};
cvar_t z_decal_fade = {"z_decal_fade", "0", CVAR_NONE};	/* old name, unused (archived configs still set it) */
/* marks stay until the pool is full (oldest goes first), like Half-Life; z_decal_life > 0
   removes them after that many seconds, fading out over the last z_decal_fadeout seconds */
cvar_t z_decal_life = {"z_decal_life", "0", CVAR_ARCHIVE};
cvar_t z_decal_fadeout = {"z_decal_fadeout", "2", CVAR_ARCHIVE};
cvar_t z_decal_max = {"z_decal_max", "512", CVAR_ARCHIVE};
/* 0 = pixel (Quake-palette pixel art, nearest filter, hard edges, dithered fade, no blending)
   1 = smooth (filtered, soft alpha). Also picks the particle texture (r_part.c). */
cvar_t z_fx_style = {"z_fx_style", "0", CVAR_ARCHIVE};
extern cvar_t z_ps1, gl_zfix;

typedef struct {
	vec3_t xyz; /* receiver-local coordinates */
	float uv[2], bary[2];
	int fan;
} zd_vertex_t;
typedef struct {
	qboolean active;
	double born;
	unsigned int serial;
	entity_t *owner; /* NULL = world; cleared BEFORE client hunk is released */
	qmodel_t *model;
	msurface_t *surface;
	vec3_t origin, angles, basis[3], center, normal;
	byte scale;
	int kind;
	int count;
	zd_vertex_t vertices[ZD_VERTS];
} zd_decal_t;
typedef struct {
	vec3_t xyz;
	float uv[2];
	byte rgba[4];
	float clip[4];
} zd_drawvert_t;
typedef struct {
	vec3_t pos, normal;
	float size;
	int kind;
} zd_request_t;
typedef struct {
	float fraction;
	vec3_t point;
	msurface_t *surface;
	qmodel_t *model;
	entity_t *owner;
} zd_hit_t;

static zd_decal_t zd_pool[ZD_MAX];
static zd_drawvert_t zd_batch[ZD_MAX * ZD_VERTS];
static zd_request_t zd_pending[ZD_PENDING];
static int zd_num_pending, zd_draws, zd_visible, zd_dropped;
static unsigned int zd_serial;
static double zd_lasttime;
static byte zd_atlas_pixels[ZD_ATLAS_W * ZD_ATLAS_H * 4];
static gltexture_t *zd_atlas;
static GLuint zd_program;
static GLint zd_ps1loc = -1, zd_pixloc = -1, zd_darkloc = -1;
static int zd_atlas_style = -1;

static int ZD_Budget (void)
{
	if (!(z_decals.value > 0)) return 0;	/* z_decals 0 = off */
	return (int)CLAMP(1, z_decal_max.value, ZD_MAX);
}

void R_Decals_Clear (void)
{
	memset(zd_pool, 0, sizeof(zd_pool));
	zd_num_pending = 0;
	zd_serial = 0;
	zd_lasttime = 0;
	zd_draws = zd_visible = zd_dropped = 0;
}

static qboolean ZD_Brush (entity_t *e)
{
	if (!e->model || e->model->type != mod_brush || e->model == cl.worldmodel)
		return false;
	/* Only opaque, unit-scale receivers. Rotated/translated stationary brushes work. */
	if ((e->scale && e->scale != ENTSCALE_DEFAULT) || ENTALPHA_DECODE(e->alpha) < 1 ||
		R_GetRenderMode(e) != kRenderNormal)
		return false;
	return true;
}

static void ZD_Basis (entity_t *e, vec3_t basis[3])
{
	AngleVectors(e->angles, basis[0], basis[1], basis[2]);
	VectorInverse(basis[1]);
}

static void ZD_Local (entity_t *e, const vec3_t world, vec3_t local)
{
	vec3_t d, basis[3]; int i;
	if (!e) { VectorCopy(world, local); return; }
	ZD_Basis(e, basis);
	VectorSubtract(world, e->origin, d);
	for (i = 0; i < 3; i++) local[i] = DotProduct(d, basis[i]);
}

static void ZD_World (const zd_decal_t *d, const vec3_t local, vec3_t world)
{
	int i;
	if (!d->owner) { VectorCopy(local, world); return; }
	VectorCopy(d->origin, world);
	for (i = 0; i < 3; i++) VectorMA(world, local[i], (float *)d->basis[i], world);
	/* Match the brush renderer's optional legacy offset. */
	if (gl_zfix.value) for (i = 0; i < 3; i++) world[i] -= DIST_EPSILON;
}

static qboolean ZD_Surface (msurface_t *s)
{
	return s->polys && s->polys->numverts >= 3 &&
		!(s->flags & (SURF_DRAWSKY | SURF_DRAWTURB | SURF_DRAWTILED | SURF_DRAWFENCE));
}

/* Winding-independent convex face test. No dependence on lightmap extents. */
static qboolean ZD_Inside (msurface_t *s, const vec3_t point)
{
	glpoly_t *p = s->polys;
	int i, sign = 0;
	for (i = 0; i < p->numverts; i++) {
		vec3_t edge, rel, cross; float side;
		VectorSubtract(p->verts[(i+1)%p->numverts], p->verts[i], edge);
		VectorSubtract(point, p->verts[i], rel);
		CrossProduct(edge, rel, cross);
		side = DotProduct(cross, s->plane->normal);
		if (fabs(side) <= 0.001f) continue;
		if (sign && (side > 0 ? 1 : -1) != sign) return false;
		sign = side > 0 ? 1 : -1;
	}
	return true;
}

static void ZD_TestSurface (qmodel_t *model, entity_t *owner, msurface_t *s,
	const vec3_t start, const vec3_t end, zd_hit_t *hit)
{
	float a, b, f, facing = (s->flags & SURF_PLANEBACK) ? -1.0f : 1.0f;
	vec3_t delta, point;
	/* Sky/liquid/fence still occlude: don't stamp a wall behind a skipped face. */
	if (!s->polys) return;
	a = (DotProduct(start, s->plane->normal) - s->plane->dist) * facing;
	b = (DotProduct(end, s->plane->normal) - s->plane->dist) * facing;
	if (a < -0.001f || b >= a || b > 0) return;
	f = a / (a-b);
	if (f < 0 || f >= hit->fraction) return;
	VectorSubtract(end, start, delta); VectorMA((float *)start, f, delta, point);
	if (!ZD_Inside(s, point)) return;
	hit->fraction = f; hit->surface = s; hit->model = model; hit->owner = owner;
	VectorCopy(point, hit->point);
}

/* Traverse only BSP nodes touched by the segment, rather than every world face. */
static void ZD_TraceNode (mnode_t *node, const vec3_t start, const vec3_t end,
	const vec3_t whole_start, const vec3_t whole_end, zd_hit_t *hit, int depth)
{
	float a, b, f; vec3_t mid; unsigned int i;
	if (node->contents < 0 || depth > 256) return;
	a = DotProduct(start, node->plane->normal) - node->plane->dist;
	b = DotProduct(end, node->plane->normal) - node->plane->dist;
	if (a > 0 && b > 0) { ZD_TraceNode(node->children[0], start, end, whole_start, whole_end, hit, depth+1); return; }
	if (a < 0 && b < 0) { ZD_TraceNode(node->children[1], start, end, whole_start, whole_end, hit, depth+1); return; }
	f = a == b ? 0 : a/(a-b);
	for (i = 0; i < 3; i++) mid[i] = start[i] + f*(end[i]-start[i]);
	ZD_TraceNode(node->children[a < 0], start, mid, whole_start, whole_end, hit, depth+1);
	for (i = 0; i < node->numsurfaces; i++)
		ZD_TestSurface(cl.worldmodel, NULL, cl.worldmodel->surfaces + node->firstsurface + i, whole_start, whole_end, hit);
	ZD_TraceNode(node->children[a >= 0], mid, end, whole_start, whole_end, hit, depth+1);
}

static void ZD_TraceBrush (entity_t *e, const vec3_t start, const vec3_t end, zd_hit_t *hit)
{
	vec3_t a, b; int i;
	if (!ZD_Brush(e)) return;
	ZD_Local(e, start, a); ZD_Local(e, end, b);
	for (i = 0; i < e->model->nummodelsurfaces; i++)
		ZD_TestSurface(e->model, e, e->model->surfaces + e->model->firstmodelsurface + i, a, b, hit);
}

static zd_hit_t ZD_Trace (const vec3_t start, const vec3_t end)
{
	zd_hit_t hit; int i;
	memset(&hit, 0, sizeof(hit)); hit.fraction = 1;
	ZD_TraceNode(cl.worldmodel->nodes, start, end, start, end, &hit, 0);
	for (i = 1; i < cl.num_entities; i++) ZD_TraceBrush(&cl_entities[i], start, end, &hit);
	for (i = 0; i < cl.num_statics; i++) ZD_TraceBrush(&cl_static_entities[i], start, end, &hit);
	return hit;
}

/* Clip a receiver triangle in decal UV space, carrying barycentric coordinates.
 * Shared with tests by extraction; maximum polygon size is 7 (triangle + 4 planes). */
typedef struct { float p[3], uv[2], bary[2]; } zd_clip_t;
static int ZD_Clip (const zd_clip_t *in, int count, zd_clip_t *out, int axis, float sign, float limit)
{
	int i, j, n = 0;
	for (i = 0; i < count; i++) {
		const zd_clip_t *a = &in[i], *b = &in[(i+1)%count];
		float da = limit - sign*a->uv[axis], db = limit - sign*b->uv[axis];
		if (da >= 0) { if (n == 12) return -1; out[n++] = *a; }
		if ((da < 0) != (db < 0)) {
			float t = da/(da-db); zd_clip_t *v;
			if (n == 12) return -1;
			v = &out[n++];
			for (j = 0; j < 3; j++) v->p[j] = a->p[j] + t*(b->p[j]-a->p[j]);
			for (j = 0; j < 2; j++) {
				v->uv[j] = a->uv[j] + t*(b->uv[j]-a->uv[j]);
				v->bary[j] = a->bary[j] + t*(b->bary[j]-a->bary[j]);
			}
		}
	}
	return n;
}

static int ZD_Oldest (void)
{
	int i, oldest = -1;
	for (i = 0; i < ZD_MAX; i++) if (zd_pool[i].active &&
		(oldest < 0 || zd_pool[i].serial < zd_pool[oldest].serial)) oldest = i;
	return oldest;
}

static qboolean ZD_Create (const zd_hit_t *hit, int kind, float size)
{
	zd_decal_t temp, *d; glpoly_t *poly;
	vec3_t axis = {0,0,1}, u, v;
	int fan, i, j, k, n, slot = -1, active = 0, budget = ZD_Budget();
	if (!budget || !hit->surface || !ZD_Surface(hit->surface)) return false;
	memset(&temp, 0, sizeof(temp));
	temp.owner = hit->owner; temp.model = hit->model; temp.surface = hit->surface; temp.kind = kind;
	VectorCopy(hit->point, temp.center);
	VectorScale(hit->surface->plane->normal, (hit->surface->flags & SURF_PLANEBACK) ? -1 : 1, temp.normal);
	if (fabs(temp.normal[2]) > 0.9f) { axis[0] = 1; axis[2] = 0; }
	CrossProduct(temp.normal, axis, u); VectorNormalize(u);
	CrossProduct(temp.normal, u, v);
	if (temp.owner) {
		VectorCopy(temp.owner->origin, temp.origin); VectorCopy(temp.owner->angles, temp.angles);
		temp.scale = temp.owner->scale; ZD_Basis(temp.owner, temp.basis);
	}
	poly = hit->surface->polys;
	/* Match the world's actual fan triangulation, also needed for PS1 reprojection. */
	for (fan = 2; fan < poly->numverts; fan++) {
		zd_clip_t a[12], b[12]; int ids[3];
		ids[0] = 0; ids[1] = fan-1; ids[2] = fan;
		memset(a, 0, sizeof(a));
		for (i = 0; i < 3; i++) {
			vec3_t rel;
			VectorCopy(poly->verts[ids[i]], a[i].p);
			VectorSubtract(a[i].p, hit->point, rel);
			a[i].uv[0] = DotProduct(rel,u)/size + 0.5f;
			a[i].uv[1] = DotProduct(rel,v)/size + 0.5f;
			if (i < 2) a[i].bary[i] = 1;
		}
		n = 3;
		for (i = 0; i < 4 && n > 0; i++) {
			n = ZD_Clip(a, n, b, i/2, (i&1) ? 1.0f : -1.0f, (i&1) ? 1.0f : 0.0f);
			if (n < 0) return false;
			memcpy(a,b,n*sizeof(*a));
		}
		for (i = 2; i < n; i++) {
			int triangle[3]; triangle[0] = 0; triangle[1] = i-1; triangle[2] = i;
			if (temp.count + 3 > ZD_VERTS) { zd_dropped++; return false; }
			for (j = 0; j < 3; j++) {
				zd_clip_t *c = &a[triangle[j]]; zd_vertex_t *dst = &temp.vertices[temp.count++];
				VectorCopy(c->p, dst->xyz); dst->fan = fan;
				for (k = 0; k < 2; k++) dst->bary[k] = c->bary[k];
				/* 4-pixel transparent gutters; no mipmap cross-tile bleed. */
				dst->uv[0] = (kind*64 + 4.5f + c->uv[0]*55.0f)/ZD_ATLAS_W;
				dst->uv[1] = (4.5f + c->uv[1]*55.0f)/ZD_ATLAS_H;
			}
		}
	}
	if (!temp.count) return false;
	for (i = 0; i < ZD_MAX; i++) { if (zd_pool[i].active) active++; else if (slot < 0) slot = i; }
	while (active >= budget) {
		i = ZD_Oldest(); if (i < 0) break;
		zd_pool[i].active = false; slot = i; active--;
	}
	if (slot < 0) return false;
	/* Wrap is practically unreachable; clear rather than break age ordering. */
	if (zd_serial == 0xffffffffu) { R_Decals_Clear(); slot = 0; }
	d = &zd_pool[slot]; *d = temp; d->active = true; d->born = cl.time; d->serial = ++zd_serial;
	return true;
}

/* Queue until rendering: CL_ParseTEnt may precede the entity updates in a packet.
 * normal is an OUTWARD normal, or zero when legacy TE supplies only a position.
 * size is full width in world units, clamped to [1,64]. No network side effects. */
qboolean R_DecalProject (const vec3_t pos, const vec3_t normal, int kind, float size)
{
	zd_request_t *r; int i;
	if (!cl.worldmodel || !ZD_Budget() || kind < 0 || kind > ZDECAL_SCORCH) return false;
	for (i = 0; i < 3; i++) if (IS_NAN(pos[i]) || IS_NAN(normal[i]) || fabs(pos[i]) > 1e7f || fabs(normal[i]) > 1e7f) return false;
	if (IS_NAN(size) || !(size > 0)) return false;
	if (zd_num_pending == ZD_PENDING) { zd_dropped++; return false; }
	r = &zd_pending[zd_num_pending++]; VectorCopy(pos, r->pos); VectorCopy(normal, r->normal);
	r->kind = kind; r->size = CLAMP(1.0f,size,64.0f); return true;
}

void R_DecalImpact (const vec3_t pos, int kind)
{
	static const float sizes[3] = {6,16,48};	/* scorch 40 -> 48 (+20%, Emre: looked small) */
	if (kind >= 0 && kind <= ZDECAL_SCORCH) R_DecalProject(pos, vec3_origin, kind, sizes[kind]);
}

static void ZD_Requests (void)
{
	int i, j, count = zd_num_pending; zd_num_pending = 0;
	for (i = 0; i < count; i++) {
		zd_request_t *r = &zd_pending[i]; zd_hit_t hit, best;
		vec3_t normal, start, end; float bestdist = 1e30f;
		memset(&best,0,sizeof(best)); VectorCopy(r->normal, normal);
		if (VectorNormalize(normal) > 0.01f) {
			VectorMA(r->pos, 2, normal, start); VectorMA(r->pos, -4, normal, end);
			best = ZD_Trace(start,end);
		} else {
			/* Legacy TE has no normal. Search six local rays; never use viewer direction. */
			float reach = r->kind == ZDECAL_SCORCH ? 48.0f : 8.0f;
			for (j = 0; j < 6; j++) {
				VectorCopy(r->pos,start); VectorCopy(start,end);
				end[j/2] += (j&1) ? reach : -reach;
				hit = ZD_Trace(start,end);
				if (hit.surface && hit.fraction*reach < bestdist) { best = hit; bestdist = hit.fraction*reach; }
			}
		}
		ZD_Create(&best,r->kind,r->size);
	}
}

static qboolean ZD_OwnerUnchanged (const zd_decal_t *d)
{
	entity_t *e = d->owner;
	if (!e) return d->model == cl.worldmodel;
	return ZD_Brush(e) && e->model == d->model && e->scale == d->scale &&
		VectorCompare(e->origin,(float *)d->origin) && VectorCompare(e->angles,(float *)d->angles);
}

/* Sample receiver's own RGB lightmap (not a floor ray) with animated lightstyles.
 * One lighting sample per mark keeps the potato path bounded. */
static void ZD_Light (const zd_decal_t *d, float rgb[3])
{
	msurface_t *s = d->surface; vec3_t world, delta;
	int x, y, sx, sy, nx, ny, c, style, i; float u, v, fu, fv;
	if (r_fullbright_cheatsafe || !cl.worldmodel->lightdata) { rgb[0]=rgb[1]=rgb[2]=1; return; }
	rgb[0]=rgb[1]=rgb[2]=0;
	sx = (s->extents[0]>>4)+1; sy = (s->extents[1]>>4)+1;
	u = (DotProduct(d->center,s->texinfo->vecs[0])+s->texinfo->vecs[0][3]-s->texturemins[0])/16;
	v = (DotProduct(d->center,s->texinfo->vecs[1])+s->texinfo->vecs[1][3]-s->texturemins[1])/16;
	u = CLAMP(0,u,sx-1); v = CLAMP(0,v,sy-1);
	x = (int)u; y = (int)v; nx = q_min(x+1,sx-1); ny = q_min(y+1,sy-1); fu=u-x; fv=v-y;
	if (s->samples) for (style=0; style<MAXLIGHTMAPS && s->styles[style]!=255; style++) {
		byte *p = s->samples + style*sx*sy*3;
		float scale = d_lightstylevalue[s->styles[style]] / (256.0f*255.0f);
		for (c=0;c<3;c++) rgb[c] += scale * (
			(1-fv)*((1-fu)*p[(y*sx+x)*3+c]+fu*p[(y*sx+nx)*3+c]) +
			fv*((1-fu)*p[(ny*sx+x)*3+c]+fu*p[(ny*sx+nx)*3+c]));
	}
	ZD_World(d,d->center,world);
	if (r_dynamic.value) for (i=0;i<MAX_DLIGHTS;i++) {
		dlight_t *dl = &cl_dlights[i]; float light;
		if (dl->die < cl.time || dl->radius <= 0) continue;
		VectorSubtract(dl->origin,world,delta); light = dl->radius - VectorLength(delta);
		if (light <= dl->minlight) continue;
		for (c=0;c<3;c++) rgb[c] += light*dl->color[c]/256.0f;
	}
	for (c=0;c<3;c++) rgb[c]=CLAMP(0,rgb[c],1);
}

/* PS1: clip against original surface triangles, then interpolate THEIR snapped
 * clip positions. Independently snapping newly clipped vertices would float
 * above/fall behind the snapped world and create cracks at decal boundaries. */
static void ZD_SnapClip (const zd_decal_t *d, const zd_vertex_t *v, const float *mvp,
	float gridx, float gridy, float out[4])
{
	int ids[3], i, j; float weights[3];
	ids[0]=0; ids[1]=v->fan-1; ids[2]=v->fan;
	weights[0]=v->bary[0]; weights[1]=v->bary[1]; weights[2]=1-weights[0]-weights[1];
	for (j=0;j<4;j++) out[j]=0;
	for (i=0;i<3;i++) {
		vec3_t world; float clip[4];
		ZD_World(d,d->surface->polys->verts[ids[i]],world);
		for (j=0;j<4;j++) clip[j]=mvp[j]*world[0]+mvp[4+j]*world[1]+mvp[8+j]*world[2]+mvp[12+j];
		if (clip[3]>0) {
			clip[0]=floorf(clip[0]/clip[3]*gridx+0.5f)/gridx*clip[3];
			clip[1]=floorf(clip[1]/clip[3]*gridy+0.5f)/gridy*clip[3];
		}
		for (j=0;j<4;j++) out[j] += weights[i]*clip[j];
	}
}

void R_Decals_CreateShaders (void)
{
	static const glsl_attrib_binding_t bindings[] = {{"Position",0},{"UV",1},{"Color",2},{"Clip",3}};
	const GLchar *vs =
		"#version 110\nattribute vec3 Position; attribute vec2 UV; attribute vec4 Color; attribute vec4 Clip;\n"
		"uniform vec4 Ps1; varying vec2 TexCoord; varying vec3 AffTex; varying vec4 Tint; varying float Depth;\n"
		"void main(){ gl_Position = Ps1.x>0.5 ? Clip : gl_ModelViewProjectionMatrix*vec4(Position,1.0);\n"
		"TexCoord=UV; AffTex=vec3(UV*gl_Position.w,gl_Position.w); Tint=Color; Depth=gl_Position.w; }\n";
	const GLchar *fs =
		"#version 110\nuniform sampler2D Atlas; uniform vec4 Ps1; uniform float Pix; uniform float Dark;\n"
		"varying vec2 TexCoord; varying vec3 AffTex; varying vec4 Tint; varying float Depth;\n"
		"float b2(vec2 a){a=floor(a);return fract(dot(a,vec2(0.5,a.y*0.75)));}\n"
		"void main(){ vec2 uv=Ps1.x>0.5 ? AffTex.xy/AffTex.z : TexCoord; vec4 t=texture2D(Atlas,uv); vec4 c=t*Tint;\n"
		"float f=gl_Fog.end>2.0 ? (gl_Fog.end-Depth)*gl_Fog.scale : exp(-gl_Fog.density*gl_Fog.density*Depth*Depth);\n"
		"if(Dark>0.5){ gl_FragColor=vec4(0.0,0.0,0.0,t.a*Tint.a*clamp(f,0.0,1.0)); return; }\n"	/* soot: blend darkens */
		"if(Pix>0.5){ if(t.a<0.5 || Tint.a<=b2(gl_FragCoord.xy*0.5)*0.25+b2(gl_FragCoord.xy)) discard; c.a=1.0; }\n"
		"c.rgb=mix(gl_Fog.color.rgb,c.rgb,clamp(f,0.0,1.0));\n"
		"if(Ps1.x>0.5) c.rgb=floor(c.rgb*Ps1.w+b2(gl_FragCoord.xy*0.5)*0.25+b2(gl_FragCoord.xy))/Ps1.w;\n"
		"gl_FragColor=c; }\n";
	zd_program=0; zd_ps1loc=-1; zd_pixloc=-1; zd_darkloc=-1;
	if (!gl_glsl_alias_able) return; /* same capability gate as the world's PS1 shader */
	zd_program=GL_CreateProgram(vs,fs,Q_COUNTOF(bindings),bindings);
	if (zd_program) {
		GLint atlas = GL_GetUniformLocation(&zd_program,"Atlas");
		zd_ps1loc=GL_GetUniformLocation(&zd_program,"Ps1");
		zd_pixloc=GL_GetUniformLocation(&zd_program,"Pix");
		zd_darkloc=GL_GetUniformLocation(&zd_program,"Dark");
		if (zd_program) { GL_UseProgramFunc(zd_program); GL_Uniform1iFunc(atlas,0); GL_UseProgramFunc(0); }
	}
}

static unsigned int ZD_Noise (int x, int y, int seed)
{
	unsigned int h=(unsigned)(x*1973+y*9277+seed*26699);
	h=(h^(h>>7))*15731u; h^=h>>13; h*=1376312589u;
	return (h>>8)&255;
}

/* nearest colour of the Quake palette, skipping the fullbright rows */
static void ZD_Palettize (byte *p)
{
	int i,best=0,bd=1<<30;
	for (i=0;i<224;i++) {
		const byte *q=(const byte *)&d_8to24table[i];
		int dr=p[0]-q[0], dg=p[1]-q[1], db=p[2]-q[2], d=dr*dr*3+dg*dg*4+db*db*2;
		if (d<bd) { bd=d; best=i; }
	}
	memcpy(p,&d_8to24table[best],3);
}

/* Scorch marks are drawn with a darkening blend (wall *= 1 - alpha): alpha is soot density,
   so the wall stays visible under the mark. Same formula as tools/fx/scorch_cell.py.
   (ax,ay) 0..13 inside the 1-pixel border; quantise picks one of a few pixel-art levels. */
static float ZD_ScorchDensity (int ax, int ay, qboolean quantise)
{
	static const float levels[6] = {0, 0.18f, 0.38f, 0.58f, 0.76f, 0.88f};
	float dx=ax-6.5f, dy=ay-6.5f, r=sqrtf(dx*dx+dy*dy)/6.5f, ang=atan2f(dy,dx);
	float n=ZD_Noise(ax+1,ay+1,9)/255.0f, d, best;
	float rays=0.5f+0.5f*sinf(ang*7+1.1f)*0.8f+0.2f*sinf(ang*3-0.6f);
	float reach=0.72f+0.30f*rays+0.08f*n;
	int i;
	if (ax<0 || ax>13 || ay<0 || ay>13 || r>=reach) return 0;
	d=0.90f*(1-powf(r/reach,1.15f))*(0.88f+0.12f*n)+0.06f;
	if (!quantise) return CLAMP(0,d,0.9f);
	for (best=levels[0],i=1;i<6;i++) if (fabsf(levels[i]-d)<fabsf(best-d)) best=levels[i];
	return best;
}

/* Pixel style: 14x14 "art pixels" per mark (each art pixel = 4x4 atlas texels, inside the
   4-texel gutter), Quake palette colours, 1-bit alpha with dithered ragged edges. */
static void ZD_PixelArt (int kind, byte *cell /* 64x64 RGBA inside the atlas, row stride ZD_ATLAS_W*4 */)
{
	int ax,ay,x,y;
	for (ay=0;ay<14;ay++) for (ax=0;ax<14;ax++) {
		float dx=ax-6.5f, dy=ay-6.5f, r=sqrtf(dx*dx+dy*dy);
		int n=ZD_Noise(ax,ay,kind+7), n2=ZD_Noise(ay,ax,kind+31);
		float ang=atan2f(dy,dx), lobes;
		byte c[4]={0,0,0,0};
		if (kind==ZDECAL_BULLET) {
			float edge=3.2f+(n2/255.0f)*1.4f;
			if (r<1.6f) { c[0]=c[1]=c[2]=8; c[3]=255; }
			else if (r<2.6f) { c[0]=c[1]=c[2]=(byte)(28+(n&15)); c[3]=255; }
			else if (r<edge && (n&3)) { c[0]=c[1]=c[2]=(byte)(58+(n&31)); c[3]=255; }	/* chipped rim */
		} else if (kind==ZDECAL_BLOOD) {
			lobes=4.2f+1.3f*sinf(ang*5+1.3f)+0.9f*sinf(ang*3-0.4f)+(n2/255.0f)*0.8f;
			if (r<lobes) { c[0]=(byte)(96+(n&31)); c[1]=(byte)(6+(n&7)); c[2]=(byte)(4+(n&7)); c[3]=255; }
			else if (n>246 && r<6.8f) { c[0]=120; c[1]=10; c[2]=8; c[3]=255; }	/* droplets */
		} else {
			float d=ZD_ScorchDensity(ax,ay,true);
			if (d>0) { c[0]=24; c[1]=18; c[2]=12; c[3]=(byte)(d*255+0.5f); }
		}
		if (c[3] && kind!=ZDECAL_SCORCH) ZD_Palettize(c);	/* scorch colour is unused (darkening blend) */
		for (y=0;y<4;y++) for (x=0;x<4;x++)
			memcpy(cell+(((4+ay*4+y)*ZD_ATLAS_W)+(4+ax*4+x))*4,c,4);
	}
}

/* textures/zero_decals.(tga|png|pcx): four square cells side by side (bullet, blood,
   scorch, spare), any cell size; leave a transparent border of 1/16 cell. Overrides the
   generated art in both styles; pixel style keeps it unfiltered. */
static qboolean ZD_LoadExternal (void)
{
	int w,h,kind,x,y,cw,mark=Hunk_LowMark();
	byte *img=Image_LoadImage("textures/zero_decals",&w,&h);
	if (!img || w<4 || h<1 || w<h*4-3 || w>h*4+3) {
		if (img) Con_Printf("zero_decals: expected 4 square cells side by side, got %dx%d\n",w,h);
		Hunk_FreeToLowMark(mark); return false;
	}
	cw=w/4;
	for (kind=0;kind<4;kind++) for (y=0;y<64;y++) for (x=0;x<64;x++) {
		int sx=kind*cw+x*cw/64, sy=y*h/64;
		memcpy(zd_atlas_pixels+(y*ZD_ATLAS_W+kind*64+x)*4,img+(sy*w+sx)*4,4);
	}
	Hunk_FreeToLowMark(mark);
	return true;
}

static void ZD_Atlas (void)
{
	int kind,x,y,style=z_fx_style.value ? 1 : 0;
	if (zd_atlas && zd_atlas_style==style) return;
	if (zd_atlas) { TexMgr_FreeTexture(zd_atlas); zd_atlas=NULL; }
	zd_atlas_style=style;
	memset(zd_atlas_pixels,0,sizeof(zd_atlas_pixels));
	if (ZD_LoadExternal()) ;
	else if (!style) for (kind=0;kind<3;kind++) ZD_PixelArt(kind,zd_atlas_pixels+kind*64*4);
	else for (kind=0;kind<3;kind++) for (y=4;y<60;y++) for (x=4;x<60;x++) {
		float dx=(x-31.5f)/26, dy=(y-31.5f)/26, r=sqrtf(dx*dx+dy*dy);
		unsigned int hash=(unsigned)(x*1973+y*9277+kind*26699);
		float noise; float a; byte *p=zd_atlas_pixels+(y*ZD_ATLAS_W+kind*64+x)*4;
		hash=(hash^(hash>>7))*15731u; noise=(hash&255)/255.0f;
		if (kind==ZDECAL_BULLET) { a=CLAMP(0,(0.8f-r)*3,1)*(0.6f+noise*0.4f); p[0]=p[1]=p[2]=(byte)(20+noise*24); }
		else if (kind==ZDECAL_BLOOD) { a=CLAMP(0,(0.85f+noise*0.12f-r)*4,1); p[0]=(byte)(100+noise*40); p[1]=5; p[2]=9; }
		else {	/* smooth density field sampled between the art pixels */
			float fx=(x-4)/4.0f-0.5f, fy=(y-4)/4.0f-0.5f;
			int ix=(int)floorf(fx), iy=(int)floorf(fy); float tx=fx-ix, ty=fy-iy;
			float d00=ZD_ScorchDensity(ix,iy,false), d10=ZD_ScorchDensity(ix+1,iy,false);
			float d01=ZD_ScorchDensity(ix,iy+1,false), d11=ZD_ScorchDensity(ix+1,iy+1,false);
			a=(d00*(1-tx)+d10*tx)*(1-ty)+(d01*(1-tx)+d11*tx)*ty;
			p[0]=24; p[1]=18; p[2]=12; p[3]=(byte)(a*255); continue;
		}
		p[3]=(byte)(a*220);
	}
	zd_atlas=TexMgr_LoadImage(NULL,"zero_decal_atlas",ZD_ATLAS_W,ZD_ATLAS_H,SRC_RGBA,zd_atlas_pixels,
		"",(src_offset_t)zd_atlas_pixels,TEXPREF_PERSIST|TEXPREF_ALPHA|TEXPREF_NOPICMIP|(style ? TEXPREF_LINEAR : TEXPREF_NEAREST));
}

void R_Decals_Draw (void)
{
	int i,j,k,n=0,nscorch=0,pass,active=0,order[ZD_MAX],ordered=0,budget=ZD_Budget();
	float mv[16],pr[16],mvp[16],gridx=1,gridy=1;
	qboolean ps1 = zd_program && z_ps1.value;
	qboolean pixel = !z_fx_style.value;
	extern cvar_t z_ps1_res;
	zd_draws=zd_visible=0;
	if (!cl.worldmodel) return;
	if (cl.time < zd_lasttime) R_Decals_Clear(); /* demo rewind */
	zd_lasttime=cl.time;
	/* Age/owner/budget cleanup even while decals or world drawing are disabled. */
	for (i=0;i<ZD_MAX;i++) if (zd_pool[i].active) {
		if (!ZD_OwnerUnchanged(&zd_pool[i]) || (z_decal_life.value>0 && cl.time-zd_pool[i].born>=z_decal_life.value)) zd_pool[i].active=false;
		else active++;
	}
	while (active>budget) { i=ZD_Oldest(); if(i<0) break; zd_pool[i].active=false; active--; }
	if (!budget) { zd_num_pending=0; return; }
	ZD_Requests();
	if (!r_drawworld_cheatsafe || r_drawflat_cheatsafe || r_lightmap_cheatsafe) return;
	if (ps1) {
		glGetFloatv(GL_MODELVIEW_MATRIX,mv); glGetFloatv(GL_PROJECTION_MATRIX,pr);
		for (i=0;i<4;i++) for (j=0;j<4;j++) {
			mvp[i*4+j]=0; for(k=0;k<4;k++) mvp[i*4+j]+=pr[k*4+j]*mv[i*4+k];
		}
		gridy=CLAMP(60.0f,z_ps1_res.value,2160.0f)*0.5f;
		gridx=gridy*(r_refdef.vrect.height>0 ? (float)r_refdef.vrect.width/r_refdef.vrect.height : 1.333f);
	}
	/* Oldest first preserves source-over overlap ordering while using one atlas draw. */
	for (i=0;i<ZD_MAX;i++) if (zd_pool[i].active) {
		j=ordered; while(j>0 && zd_pool[order[j-1]].serial>zd_pool[i].serial) { order[j]=order[j-1]; j--; }
		order[j]=i; ordered++;
	}
	/* Scorch marks first (darkening blend), then bullet holes and blood over the soot. */
	for (pass=0;pass<2;pass++) {
	if (pass) nscorch=n;
	for (i=0;i<ordered;i++) {
		zd_decal_t *d=&zd_pool[order[i]]; vec3_t world,normal,rel; float rgb[3],alpha=1;
		if ((d->kind==ZDECAL_SCORCH) != !pass) continue;
		if (d->owner) {
			qboolean visible=false;
			if (!r_drawentities.value) continue;
			for(j=0;j<cl_numvisedicts;j++) if(cl_visedicts[j]==d->owner) { visible=true; break; }
			if (!visible) continue;
		} else if (d->surface->visframe != r_framecount) continue;
		ZD_World(d,d->center,world); VectorSubtract(r_refdef.vieworg,world,rel);
		if (d->owner) { normal[0]=normal[1]=normal[2]=0; for(j=0;j<3;j++) VectorMA(normal,d->normal[j],d->basis[j],normal); }
		else VectorCopy(d->normal,normal);
		if (DotProduct(rel,normal)<0) continue;
		if (Zero_FogCullActive() && -DotProduct(rel,vpn)>Zero_FogCullDist()+64) continue;
		if (z_decal_life.value>0) alpha=CLAMP(0,(z_decal_life.value-(cl.time-d->born))/q_max(0.05f,z_decal_fadeout.value),1);
		ZD_Light(d,rgb);
		for(j=0;j<d->count;j++) {
			zd_drawvert_t *dst=&zd_batch[n++]; zd_vertex_t *src=&d->vertices[j];
			ZD_World(d,src->xyz,dst->xyz); VectorMA(dst->xyz,ZD_BIAS,normal,dst->xyz);
			dst->uv[0]=src->uv[0]; dst->uv[1]=src->uv[1];
			for(k=0;k<3;k++) dst->rgba[k]=(byte)(rgb[k]*255);
			dst->rgba[3]=(byte)(alpha*255);
			if (ps1) ZD_SnapClip(d,src,mvp,gridx,gridy,dst->clip);
		}
		zd_visible++;
	}
	}
	if (!n) return;
	ZD_Atlas(); GL_DisableMultitexture(); GL_SelectTexture(GL_TEXTURE0_ARB); GL_Bind(zd_atlas);
	GL_ClearBufferBindings();
	if (GL_ClientActiveTextureFunc) GL_ClientActiveTextureFunc(GL_TEXTURE0_ARB);
	glDepthMask(GL_FALSE);
	glDisable(GL_CULL_FACE); glTexEnvf(GL_TEXTURE_ENV,GL_TEXTURE_ENV_MODE,GL_MODULATE);
	GL_PolygonOffset(-1);
	if (zd_program) {
		GL_UseProgramFunc(zd_program); Zero_SetPS1Uniform(zd_ps1loc);
		for(i=0;i<4;i++) GL_EnableVertexAttribArrayFunc(i);
		GL_VertexAttribPointerFunc(0,3,GL_FLOAT,GL_FALSE,sizeof(zd_drawvert_t),zd_batch[0].xyz);
		GL_VertexAttribPointerFunc(1,2,GL_FLOAT,GL_FALSE,sizeof(zd_drawvert_t),zd_batch[0].uv);
		GL_VertexAttribPointerFunc(2,4,GL_UNSIGNED_BYTE,GL_TRUE,sizeof(zd_drawvert_t),zd_batch[0].rgba);
		GL_VertexAttribPointerFunc(3,4,GL_FLOAT,GL_FALSE,sizeof(zd_drawvert_t),zd_batch[0].clip);
	} else {
		glEnableClientState(GL_VERTEX_ARRAY); glEnableClientState(GL_TEXTURE_COORD_ARRAY); glEnableClientState(GL_COLOR_ARRAY);
		glVertexPointer(3,GL_FLOAT,sizeof(zd_drawvert_t),zd_batch[0].xyz);
		glTexCoordPointer(2,GL_FLOAT,sizeof(zd_drawvert_t),zd_batch[0].uv);
		glColorPointer(4,GL_UNSIGNED_BYTE,sizeof(zd_drawvert_t),zd_batch[0].rgba);
	}
	if (nscorch) {	/* soot: wall *= 1 - alpha, in both styles (one blend, cheap on old GPUs) */
		glEnable(GL_BLEND); glBlendFunc(GL_ZERO,GL_ONE_MINUS_SRC_ALPHA); glDisable(GL_ALPHA_TEST);
		if (zd_program) {
			if (zd_pixloc>=0) GL_Uniform1fFunc(zd_pixloc,0.0f);
			if (zd_darkloc>=0) GL_Uniform1fFunc(zd_darkloc,1.0f);
		}
		glDrawArrays(GL_TRIANGLES,0,nscorch); zd_draws++;
	}
	if (n>nscorch) {
		/* pixel style: hard edges, no blending (cheaper fill on old GPUs); the GLSL path fades
		   with an ordered dither, the fixed-function path with a plain alpha test */
		if (pixel) {
			glDisable(GL_BLEND);
			if (zd_program) glDisable(GL_ALPHA_TEST); else { glEnable(GL_ALPHA_TEST); glAlphaFunc(GL_GREATER,0.5f); }
		} else {
			glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA); glDisable(GL_ALPHA_TEST);
		}
		if (zd_program) {
			if (zd_pixloc>=0) GL_Uniform1fFunc(zd_pixloc,pixel ? 1.0f : 0.0f);
			if (zd_darkloc>=0) GL_Uniform1fFunc(zd_darkloc,0.0f);
		}
		glDrawArrays(GL_TRIANGLES,nscorch,n-nscorch); zd_draws++;
	}
	if (zd_program) { for(i=0;i<4;i++) GL_DisableVertexAttribArrayFunc(i); GL_UseProgramFunc(0); }
	else { glDisableClientState(GL_COLOR_ARRAY); glDisableClientState(GL_TEXTURE_COORD_ARRAY); glDisableClientState(GL_VERTEX_ARRAY); }
	GL_PolygonOffset(0); if(gl_cull.value) glEnable(GL_CULL_FACE);
	if (pixel && !zd_program) { glDisable(GL_ALPHA_TEST); glAlphaFunc(GL_GREATER,0.666f); }
	glDepthMask(GL_TRUE); glDisable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA,GL_ONE_MINUS_SRC_ALPHA);
	glTexEnvf(GL_TEXTURE_ENV,GL_TEXTURE_ENV_MODE,GL_REPLACE); glColor4f(1,1,1,1);
}

static void ZD_Test_f (void)
{
	vec3_t end,u,v,normal,axis={0,0,1}; zd_hit_t hit; int i,made=0;
	if (cls.state!=ca_connected || !cl.worldmodel) return;
	VectorMA(r_refdef.vieworg,2048,vpn,end); hit=ZD_Trace(r_refdef.vieworg,end);
	if (!hit.surface || !ZD_Surface(hit.surface)) { Con_Printf("z_decaltest: no opaque wall\n"); return; }
	VectorScale(hit.surface->plane->normal,(hit.surface->flags&SURF_PLANEBACK)?-1:1,normal);
	if(fabs(normal[2])>0.9f) { axis[0]=1; axis[2]=0; }
	CrossProduct(normal,axis,u); VectorNormalize(u); CrossProduct(normal,u,v);
	for(i=0;i<50;i++) {
		zd_hit_t mark=hit;
		VectorMA(mark.point,((i%10)-4.5f)*7,u,mark.point);
		VectorMA(mark.point,((i/10)-2.0f)*7,v,mark.point);
		if (ZD_Create(&mark,i%3,6)) made++;
	}
	Con_Printf("z_decaltest: %d/50 created; budget %d (oldest evicted); edge clipping may reject marks\n",made,ZD_Budget());
}

static void ZD_Stats_f (void)
{
	int i,count=0; for(i=0;i<ZD_MAX;i++) if(zd_pool[i].active) count++;
	Con_Printf("decals %d/%d, visible %d, atlas draws %d, queued %d, dropped %d\n",count,ZD_Budget(),zd_visible,zd_draws,zd_num_pending,zd_dropped);
}

static void ZD_FxStyle_f (cvar_t *var)
{
	(void)var;
	Zero_FxStyleParticles();	/* the decal atlas rebuilds itself on the next draw */
}

void R_Decals_Init (void)
{
	Cvar_RegisterVariable(&z_decals); Cvar_RegisterVariable(&z_decal_fade); Cvar_RegisterVariable(&z_decal_life); Cvar_RegisterVariable(&z_decal_fadeout); Cvar_RegisterVariable(&z_decal_max);
	Cvar_RegisterVariable(&z_fx_style); Cvar_SetCallback(&z_fx_style,ZD_FxStyle_f);
	Cmd_AddCommand("z_decaltest",ZD_Test_f); Cmd_AddCommand("z_decalstats",ZD_Stats_f);
	R_Decals_Clear();
}
