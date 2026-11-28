#include "zero_skel.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <float.h>
#include <limits.h>
#include <errno.h>
#include <ctype.h>

#ifdef ZERO_OWN_STRTOD	/* 32-bit Windows: see zero_strtod.c */
#include <stdlib.h>
double Zero_strtod (const char *s, char **endptr);
#undef strtod
#define strtod Zero_strtod
#endif

static uint32_t u32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}
static float f32(const unsigned char *p)
{
    uint32_t u = u32(p); float f; memcpy(&f, &u, 4); return f;
}
static int parent_id(uint32_t p, uint32_t index)
{
    if (p == UINT32_MAX) return -1;
    return p < index ? (int)p : -2;
}
static int span(size_t len, uint32_t off, uint64_t count, size_t stride)
{
    if (!count) return off == 0;
    return off >= 124 && !(off & 3) && off <= len && count <= (len-off)/stride;
}
static int text_name(const unsigned char *b, const uint32_t *h, uint32_t n, char *dst)
{
    const unsigned char *s, *end; size_t size;
    if (n >= h[3]) return 0;
    s = b+h[4]+n;
    end = (const unsigned char *)memchr(s, 0, h[3]-n);
    if (!end) return 0;
    size = (size_t)(end-s);
    if (dst) {
        if (size >= ZSKEL_NAME) return 0;
        memcpy(dst, s, size+1);
    }
    return 1;
}
static int normalize(float q[4])
{
    double n = 0; int i;
    for (i=0;i<4;i++) { if (!isfinite(q[i])) return 0; n += (double)q[i]*q[i]; }
    if (n < 1e-30) return 0;
    n = 1/sqrt(n);
    for (i=0;i<4;i++) q[i] = (float)(q[i]*n);
    return 1;
}
static void quat_mul(const float a[4], const float b[4], float out[4])
{
    float q[4];
    q[0]=a[3]*b[0]+a[0]*b[3]+a[1]*b[2]-a[2]*b[1];
    q[1]=a[3]*b[1]-a[0]*b[2]+a[1]*b[3]+a[2]*b[0];
    q[2]=a[3]*b[2]+a[0]*b[1]-a[1]*b[0]+a[2]*b[3];
    q[3]=a[3]*b[3]-a[0]*b[0]-a[1]*b[1]-a[2]*b[2];
    memcpy(out,q,sizeof(q));
}
static void pose_matrix(const zskel_pose_t *p, zskel_mat34_t *m)
{
    float x=p->rotation[0], y=p->rotation[1], z=p->rotation[2], w=p->rotation[3];
    int i,j;
    m->m[0][0]=1-2*(y*y+z*z); m->m[0][1]=2*(x*y-z*w); m->m[0][2]=2*(x*z+y*w);
    m->m[1][0]=2*(x*y+z*w); m->m[1][1]=1-2*(x*x+z*z); m->m[1][2]=2*(y*z-x*w);
    m->m[2][0]=2*(x*z-y*w); m->m[2][1]=2*(y*z+x*w); m->m[2][2]=1-2*(x*x+y*y);
    for(i=0;i<3;i++) { for(j=0;j<3;j++) m->m[i][j]*=p->scale[j]; m->m[i][3]=p->position[i]; }
}
static void matrix_mul(const zskel_mat34_t *a, const zskel_mat34_t *b, zskel_mat34_t *out)
{
    zskel_mat34_t c; int i,j,k;
    for(i=0;i<3;i++) for(j=0;j<4;j++) {
        double v=j==3 ? a->m[i][3] : 0;
        for(k=0;k<3;k++) v+=(double)a->m[i][k]*b->m[k][j];
        c.m[i][j]=(float)v;
    }
    *out=c;
}
static int matrix_finite(const zskel_mat34_t *m)
{
    int i,j;
    for(i=0;i<3;i++) for(j=0;j<4;j++) if(!isfinite(m->m[i][j])) return 0;
    return 1;
}
static int inverse(const zskel_mat34_t *a, zskel_mat34_t *b)
{
    double r[3][3], det; int i,j,k;
    for(i=0;i<3;i++) for(j=0;j<3;j++)
        r[j][i]=(double)a->m[(i+1)%3][(j+1)%3]*a->m[(i+2)%3][(j+2)%3]
               -(double)a->m[(i+1)%3][(j+2)%3]*a->m[(i+2)%3][(j+1)%3];
    det=a->m[0][0]*r[0][0]+a->m[0][1]*r[1][0]+a->m[0][2]*r[2][0];
    if (!isfinite(det) || fabs(det)<1e-30) return 0;
    for(i=0;i<3;i++) {
        double t=0;
        for(j=0;j<3;j++) { r[i][j]/=det; b->m[i][j]=(float)r[i][j]; }
        for(k=0;k<3;k++) t-=r[i][k]*a->m[k][3];
        b->m[i][3]=(float)t;
    }
    return matrix_finite(b);
}
static int channels_pose(const float v[10], zskel_pose_t *p)
{
    int i;
    for(i=0;i<10;i++) if(!isfinite(v[i]) || fabsf(v[i])>1e10f) return 0;
    memcpy(p->position,v,3*sizeof(float)); memcpy(p->rotation,v+3,4*sizeof(float));
    memcpy(p->scale,v+7,3*sizeof(float));
    return normalize(p->rotation);
}
static int decode_frames(const unsigned char *b, const uint32_t *h, zskel_pose_t *out)
{
    uint32_t frame,bone,c; size_t channel=0;
    for(frame=0;frame<h[19];frame++) for(bone=0;bone<h[15];bone++) {
        const unsigned char *p=b+h[16]+(size_t)bone*88;
        uint32_t mask=u32(p+4); float v[10]; zskel_pose_t pose;
        for(c=0;c<10;c++) {
            double value=f32(p+8+c*4);
            if(mask & (1u<<c)) {
                const unsigned char *s=b+h[21]+2*channel++;
                value+=((unsigned)s[0]+((unsigned)s[1]<<8))*(double)f32(p+48+c*4);
            }
            if(!isfinite(value) || fabs(value)>1e10) return 0;
            v[c]=(float)value;
        }
        if(!channels_pose(v,&pose)) return 0;
        if(out) out[(size_t)frame*h[13]+bone]=pose;
    }
    return 1;
}

int zskel_load_iqm(const void *buf, size_t len, zskel_model_t *out, zskel_alloc_fn alloc)
{
    const unsigned char *b=(const unsigned char *)buf;
    uint32_t h[27],i,j,channels=0,ext; size_t frame_bytes, file_offset,total;
    zskel_model_t m; zskel_mat34_t bind[ZSKEL_MAX_BONES];
    static const unsigned char magic[16]="INTERQUAKEMODEL";
    if(!buf || !out || len<124 || sizeof(float)!=4 || FLT_RADIX!=2 || FLT_MANT_DIG!=24) return ZSKEL_INVALID;
    if(memcmp(b,magic,16)) return ZSKEL_INVALID;
    for(i=0;i<27;i++) h[i]=u32(b+16+i*4);
    if(h[0]!=2 || h[1]<124 || h[1]>len) return ZSKEL_INVALID;
    len=h[1];
    if(len>ZSKEL_MAX_BYTES || h[13]>ZSKEL_MAX_BONES || h[17]>ZSKEL_MAX_SEQUENCES ||
       h[5]>ZSKEL_MAX_MESHES || h[7]>ZSKEL_MAX_ARRAYS) return ZSKEL_LIMIT;
    if(!h[13] || (h[15] && h[15]!=h[13]) || (h[19] && h[15]!=h[13]) || (h[17] && !h[19])) return ZSKEL_INVALID;
    if(!span(len,h[4],h[3],1) || !span(len,h[6],h[5],24) || !span(len,h[9],h[7],20) ||
       !span(len,h[11],h[10],12) || !span(len,h[14],h[13],48) || !span(len,h[16],h[15],88) ||
       !span(len,h[18],h[17],20) || !span(len,h[21],(uint64_t)h[19]*h[20],2) ||
       !span(len,h[24],h[23],1)) return ZSKEL_INVALID;
    if(h[12] && !span(len,h[12],h[10],12)) return ZSKEL_INVALID;
    if(h[22] && !span(len,h[22],h[19],32)) return ZSKEL_INVALID;
    if(!h[3] || b[h[4]]!=0) return ZSKEL_INVALID;
    if(h[25]>len/16) return ZSKEL_INVALID;
    ext=h[26];
    for(i=0;i<h[25];i++) {
        const unsigned char *e;
        if(!span(len,ext,1,16)) return ZSKEL_INVALID;
        e=b+ext;
        if(!text_name(b,h,u32(e),NULL) || !span(len,u32(e+8),u32(e+4),1)) return ZSKEL_INVALID;
        ext=u32(e+12);
    }
    if(ext) return ZSKEL_INVALID;
    memset(&m,0,sizeof(m));
    m.num_bones=(int)h[13]; m.num_sequences=(int)h[17]; m.num_meshes=(int)h[5]; m.num_arrays=(int)h[7];
    m.num_frames=h[19]; m.num_vertices=h[8]; m.num_triangles=h[10]; m.triangles_offset=h[11];
    for(i=0;i<h[13];i++) {
        const unsigned char *p=b+h[14]+i*48; float v[10]; zskel_mat34_t local;
        zskel_joint_t *joint=&m.joints[i];
        if(!text_name(b,h,u32(p),joint->name)) return ZSKEL_INVALID;
        joint->parent=parent_id(u32(p+4),i);
        if(joint->parent==-2) return ZSKEL_INVALID;
        for(j=0;j<10;j++) v[j]=f32(p+8+j*4);
        if(!channels_pose(v,&joint->bind)) return ZSKEL_INVALID;
        pose_matrix(&joint->bind,&local);
        if(joint->parent<0) bind[i]=local; else matrix_mul(&bind[joint->parent],&local,&bind[i]);
        if(!matrix_finite(&bind[i]) || !inverse(&bind[i],&m.inverse_bind[i])) return ZSKEL_INVALID;
        for(j=0;j<i;j++) if(!strcmp(joint->name,m.joints[j].name)) return ZSKEL_INVALID;
    }
    for(i=0;i<h[15];i++) {
        const unsigned char *p=b+h[16]+i*88; uint32_t mask=u32(p+4);
        if(parent_id(u32(p),i)!=m.joints[i].parent || mask>1023) return ZSKEL_INVALID;
        for(j=0;j<10;j++) {
            if(!isfinite(f32(p+8+4*j)) || !isfinite(f32(p+48+4*j))) return ZSKEL_INVALID;
            channels+=(mask>>j)&1;
        }
    }
    if(channels!=h[20]) return ZSKEL_INVALID;
    for(i=0;i<h[17];i++) {
        const unsigned char *p=b+h[18]+i*20; zskel_sequence_t *s=&m.sequences[i];
        if(!text_name(b,h,u32(p),s->name)) return ZSKEL_INVALID;
        s->first_frame=u32(p+4); s->num_frames=u32(p+8); s->fps=f32(p+12); s->loop=(u32(p+16)&1)!=0;
        if(!s->num_frames || s->first_frame>h[19] || s->num_frames>h[19]-s->first_frame || !isfinite(s->fps) || s->fps<=0) return ZSKEL_INVALID;
        for(j=0;j<i;j++) if(!strcmp(s->name,m.sequences[j].name)) return ZSKEL_INVALID;
    }
    for(i=0;i<h[5];i++) {
        const unsigned char *p=b+h[6]+i*24; zskel_mesh_t *mesh=&m.meshes[i];
        if(!text_name(b,h,u32(p),mesh->name) || !text_name(b,h,u32(p+4),mesh->material)) return ZSKEL_INVALID;
        mesh->first_vertex=u32(p+8); mesh->num_vertices=u32(p+12); mesh->first_triangle=u32(p+16); mesh->num_triangles=u32(p+20);
        if(mesh->first_vertex>h[8] || mesh->num_vertices>h[8]-mesh->first_vertex || mesh->first_triangle>h[10] || mesh->num_triangles>h[10]-mesh->first_triangle) return ZSKEL_INVALID;
        for(j=0;j<mesh->num_triangles;j++) {
            unsigned k; const unsigned char *tri=b+h[11]+12*((size_t)mesh->first_triangle+j);
            for(k=0;k<3;k++) if(u32(tri+4*k)<mesh->first_vertex || u32(tri+4*k)-mesh->first_vertex>=mesh->num_vertices) return ZSKEL_INVALID;
        }
    }
    for(i=0;i<h[10];i++) for(j=0;j<3;j++) {
        size_t pos=(size_t)i*12+j*4;
        if(u32(b+h[11]+pos)>=h[8]) return ZSKEL_INVALID;
        if(h[12] && u32(b+h[12]+pos)!=UINT32_MAX && u32(b+h[12]+pos)>=h[10]) return ZSKEL_INVALID;
    }
    for(i=0;i<h[7];i++) {
        static const unsigned bytes[9]={1,1,2,2,4,4,2,4,8};
        static const unsigned sizes[7]={3,2,3,4,4,4,4};
        const unsigned char *p=b+h[9]+i*20; zskel_array_t *a=&m.arrays[i]; uint64_t elements;
        a->type=u32(p); a->format=u32(p+8); a->size=u32(p+12); a->offset=u32(p+16);
        if(a->format>8 || !a->size || a->size>16) return ZSKEL_INVALID;
        elements=(uint64_t)h[8]*a->size;
        if(!span(len,a->offset,elements,bytes[a->format]) || (a->format==8 && (a->offset&7))) return ZSKEL_INVALID;
        if(a->type<7) {
            if(a->size!=sizes[a->type] || a->format!=(a->type<4 ? 7u : 1u)) return ZSKEL_INVALID;
            for(j=0;j<i;j++) if(m.arrays[j].type==a->type) return ZSKEL_INVALID;
        } else if(a->type<16 || !text_name(b,h,a->type-16,NULL)) return ZSKEL_INVALID;
        if(a->format==7) {
            size_t k;
            for(k=0;k<(size_t)elements;k++) if(!isfinite(f32(b+a->offset+k*4))) return ZSKEL_INVALID;
        }
        if(a->type==4) {
            size_t k;
            for(k=0;k<(size_t)elements;k++) if(b[a->offset+k]>=h[13]) return ZSKEL_INVALID;
        }
        if(a->type==5) for(j=0;j<h[8];j++) {
            const unsigned char *w=b+a->offset+(size_t)j*4;
            if((unsigned)w[0]+w[1]+w[2]+w[3]!=255) return ZSKEL_INVALID;
        }
    }
    if(h[8]) {
        unsigned present=0;
        for(i=0;i<h[7];i++) if(m.arrays[i].type<7) present|=1u<<m.arrays[i].type;
        if(!(present&1) || ((present>>4)&3)!=3) return ZSKEL_INVALID;
    }
    if(h[22]) for(i=0;i<h[19];i++) {
        const unsigned char *p=b+h[22]+(size_t)i*32;
        for(j=0;j<8;j++) if(!isfinite(f32(p+j*4))) return ZSKEL_INVALID;
        for(j=0;j<3;j++) if(f32(p+j*4)>f32(p+12+j*4)) return ZSKEL_INVALID;
        if(f32(p+24)<0 || f32(p+28)<0) return ZSKEL_INVALID;
    }
    if((uint64_t)h[19]*h[13]>ZSKEL_MAX_BYTES/sizeof(zskel_pose_t)) return ZSKEL_LIMIT;
    frame_bytes=(size_t)h[19]*h[13]*sizeof(zskel_pose_t);
    file_offset=frame_bytes; /* pose size is a multiple of float alignment */
    if(frame_bytes>ZSKEL_MAX_BYTES-len) return ZSKEL_LIMIT;
    total=file_offset+len;
    if(!decode_frames(b,h,NULL)) return ZSKEL_INVALID;
    m.storage=(alloc ? alloc : malloc)(total);
    if(!m.storage) return ZSKEL_NOMEM;
    m.frames=(zskel_pose_t *)m.storage;
    m.iqm_data=(const unsigned char *)m.storage+file_offset; m.iqm_size=len;
    memcpy((void *)m.iqm_data,b,len);
    (void)decode_frames(m.iqm_data,h,m.frames);
    *out=m;
    return ZSKEL_OK;
}
void zskel_release(zskel_model_t *m, zskel_free_fn dealloc)
{
    if(!m) return;
    if(m->storage) (dealloc ? dealloc : free)(m->storage);
    memset(m,0,sizeof(*m));
}

static void interpolate(const zskel_pose_t *a, const zskel_pose_t *b, float t, zskel_pose_t *out)
{
    zskel_pose_t p; float dot=0,sign; int i;
    for(i=0;i<4;i++) dot+=a->rotation[i]*b->rotation[i];
    sign=dot<0 ? -1.0f : 1.0f;
    for(i=0;i<3;i++) { p.position[i]=(1-t)*a->position[i]+t*b->position[i]; p.scale[i]=(1-t)*a->scale[i]+t*b->scale[i]; }
    for(i=0;i<4;i++) p.rotation[i]=(1-t)*a->rotation[i]+t*sign*b->rotation[i];
    (void)normalize(p.rotation); *out=p;
}
static float clamp01(float x) { return x<0 ? 0 : x>1 ? 1 : x; }
int zskel_eval_pose(const zskel_model_t *m, int seq, double time, zskel_pose_t *out)
{
    const zskel_sequence_t *s; double f,period; uint32_t a,b; int i;
    if(!m || !out || seq<0 || seq>=m->num_sequences || !isfinite(time)) return ZSKEL_INVALID;
    s=&m->sequences[seq]; period=(double)s->num_frames/s->fps;
    if(s->loop) { double phase=fmod(time,period); if(phase<0) phase+=period; f=phase*s->fps; if(f>=s->num_frames) f=0; }
    else { f=time<=0 ? 0 : time>=((double)s->num_frames-1)/s->fps ? s->num_frames-1 : time*s->fps; }
    a=(uint32_t)floor(f); b=a+1;
    if(b>=s->num_frames) b=s->loop ? 0 : a;
    for(i=0;i<m->num_bones;i++) interpolate(&m->frames[((size_t)s->first_frame+a)*m->num_bones+i],&m->frames[((size_t)s->first_frame+b)*m->num_bones+i],(float)(f-a),&out[i]);
    return ZSKEL_OK;
}
int zskel_blend_layer(const zskel_model_t *m, const zskel_pose_t *a, const zskel_pose_t *b, float t, const float *weights, zskel_pose_t *out)
{
    int i;
    if(!m || !a || !b || !out || !isfinite(t)) return ZSKEL_INVALID;
    if(weights) for(i=0;i<m->num_bones;i++) if(!isfinite(weights[i])) return ZSKEL_INVALID;
    for(i=0;i<m->num_bones;i++) interpolate(&a[i],&b[i],clamp01(t)* (weights ? clamp01(weights[i]) : 1),&out[i]);
    return ZSKEL_OK;
}
int zskel_blend(const zskel_model_t *m, const zskel_pose_t *a, const zskel_pose_t *b, float t, zskel_pose_t *out)
{ return zskel_blend_layer(m,a,b,t,NULL,out); }
int zskel_apply_controller(const zskel_model_t *m, int ctl, float value, zskel_pose_t *local)
{
    const zskel_controller_t *c; float q[4]={0,0,0,0}, angle;
    if(!m || !local || ctl<0 || ctl>3 || !isfinite(value)) return ZSKEL_INVALID;
    c=&m->controllers[ctl]; if(!c->enabled) return ZSKEL_NOT_FOUND;
    if(value<c->min_degrees) value=c->min_degrees;
    if(value>c->max_degrees) value=c->max_degrees;
    angle=(float)(fmod((double)value,360.0)*0.008726646259971648);
    q[c->axis]=sinf(angle); q[3]=cosf(angle);
    quat_mul(local[c->bone].rotation,q,local[c->bone].rotation);
    (void)normalize(local[c->bone].rotation); return ZSKEL_OK;
}
int zskel_build_matrices(const zskel_model_t *m, const zskel_pose_t *local, zskel_mat34_t *out_model, zskel_mat34_t *out_skin)
{
    int i;
    if(!m || !local || !out_model || out_model==out_skin) return ZSKEL_INVALID;
    for(i=0;i<m->num_bones;i++) {
        zskel_mat34_t a; int parent=m->joints[i].parent;
        pose_matrix(&local[i],&a);
        if(parent<0) out_model[i]=a; else matrix_mul(&out_model[parent],&a,&out_model[i]);
        if(!matrix_finite(&out_model[i])) return ZSKEL_INVALID;
        if(out_skin) { matrix_mul(&out_model[i],&m->inverse_bind[i],&out_skin[i]); if(!matrix_finite(&out_skin[i])) return ZSKEL_INVALID; }
    }
    return ZSKEL_OK;
}
static void transform(const zskel_mat34_t *m, const float p[3], float out[3])
{
    int i; for(i=0;i<3;i++) out[i]=m->m[i][0]*p[0]+m->m[i][1]*p[1]+m->m[i][2]*p[2]+m->m[i][3];
}
int zskel_attachment(const zskel_model_t *m, const zskel_mat34_t *model, int idx, float origin[3], float axes[3][3])
{
    const zskel_attachment_t *a; int i,j;
    if(!m || !model || !origin || idx<0 || idx>=m->num_attachments) return ZSKEL_INVALID;
    a=&m->attachments[idx]; transform(&model[a->bone],a->offset,origin);
    if(axes) for(i=0;i<3;i++) for(j=0;j<3;j++) axes[i][j]=model[a->bone].m[j][i];
    return ZSKEL_OK;
}
int zskel_hitbox(const zskel_model_t *m, const zskel_mat34_t *model, int idx, zskel_obb_t *out)
{
    const zskel_hitbox_t *h; float center[3]; int i,j;
    if(!m || !model || !out || idx<0 || idx>=m->num_hitboxes) return ZSKEL_INVALID;
    h=&m->hitboxes[idx]; out->group=h->group;
    for(i=0;i<3;i++) center[i]=0.5f*h->mins[i]+0.5f*h->maxs[i];
    transform(&model[h->bone],center,out->center);
    for(i=0;i<3;i++) for(j=0;j<3;j++) out->half_axis[i][j]=model[h->bone].m[j][i]*(0.5f*h->maxs[i]-0.5f*h->mins[i]);
    for(i=0;i<8;i++) { float corner[3]; for(j=0;j<3;j++) corner[j]=(i&(1<<j)) ? h->maxs[j] : h->mins[j]; transform(&model[h->bone],corner,out->corners[i]); }
    return ZSKEL_OK;
}

/* Small line lexer: no global strtok state, no truncation, comments only outside quotes. */
static int tokens(char *line, char *tok[64])
{
    char *r=line,*w=line; int n=0;
    while(*r) {
        int quoted=0;
        while(isspace((unsigned char)*r)) r++;
        if(!*r || (r[0]=='/' && r[1]=='/')) break;
        if(n==64) return -1;
        tok[n++]=w;
        if(*r=='"') { quoted=1; r++; }
        while(*r) {
            if(quoted) {
                if(*r=='"') break;
                if(*r=='\\' && (r[1]=='"' || r[1]=='\\')) r++;
            } else if(isspace((unsigned char)*r) || (r[0]=='/' && r[1]=='/')) break;
            *w++=*r++;
        }
        if(quoted) {
            if(*r!='"') return -1;
            r++;
            if(*r && !isspace((unsigned char)*r) && !(r[0]=='/' && r[1]=='/')) return -1;
        }
        /* Consume delimiter before writing NUL: r and w can be identical. */
        if(r[0]=='/' && r[1]=='/') { *w=0; break; }
        if(*r) r++;
        *w++=0;
    }
    return n;
}
static int copy_string(char *out, size_t cap, const char *in)
{
    size_t n=strlen(in); if(n>=cap) return 0; memcpy(out,in,n+1); return 1;
}
static int number(const char *s, float *v)
{
    char *end; double d;
    if(!*s) return 0;
    errno=0; d=strtod(s,&end);
    if(errno || *end || !isfinite(d) || fabs(d)>1e10) return 0;
    *v=(float)d; return 1;
}
static int integer(const char *s, int *v)
{
    char *end; long x;
    if(!*s) return 0;
    errno=0; x=strtol(s,&end,10);
    if(errno || *end || x<0 || x>INT_MAX) return 0;
    *v=(int)x; return 1;
}
static int find_bone(const zskel_model_t *m, const char *name)
{
    int i; for(i=0;i<m->num_bones;i++) if(!strcmp(name,m->joints[i].name)) return i; return -1;
}
static int find_seq(const zskel_model_t *m, const char *name)
{
    int i; for(i=0;i<m->num_sequences;i++) if(!strcmp(name,m->sequences[i].name)) return i; return -1;
}
static int parse_line(zskel_model_t *m, int n, char **t)
{
    int i,id,bone;
    if(!n) return ZSKEL_OK;
    if(!strcmp(t[0],"sequence")) {
        zskel_sequence_t *s; int have_loop=0,have_activity=0;
        if(n<4 || strcmp(t[2],"fps")) return ZSKEL_SYNTAX;
        id=find_seq(m,t[1]); if(id<0) return ZSKEL_NOT_FOUND;
        s=&m->sequences[id];
        if(!number(t[3],&s->fps) || s->fps<=0) return ZSKEL_SYNTAX;
        s->loop=0;
        for(i=4;i<n;i++) {
            if(!strcmp(t[i],"loop") && !have_loop) { s->loop=1; have_loop=1; }
            else if(!strcmp(t[i],"activity") && !have_activity && i+1<n) {
                if(!copy_string(s->activity,sizeof(s->activity),t[++i])) return ZSKEL_LIMIT;
                have_activity=1;
            } else return ZSKEL_SYNTAX;
        }
    } else if(!strcmp(t[0],"event")) {
        zskel_event_t *e; size_t used=0; int frame;
        if(n<4 || !integer(t[2],&frame)) return ZSKEL_SYNTAX;
        id=find_seq(m,t[1]); if(id<0) return ZSKEL_NOT_FOUND;
        if((uint32_t)frame>=m->sequences[id].num_frames) return ZSKEL_INVALID;
        if(m->num_events==ZSKEL_MAX_EVENTS) return ZSKEL_LIMIT;
        e=&m->events[m->num_events++]; memset(e,0,sizeof(*e)); e->sequence=id; e->frame=(uint32_t)frame;
        if(!copy_string(e->name,sizeof(e->name),t[3]) || !*t[3]) return ZSKEL_SYNTAX;
        for(i=4;i<n;i++) {
            size_t len=strlen(t[i]);
            if(used+len+(i>4 ? 1u : 0u)>=sizeof(e->params)) return ZSKEL_LIMIT;
            if(i>4) e->params[used++]=' ';
            memcpy(e->params+used,t[i],len+1); used+=len;
        }
    } else if(!strcmp(t[0],"attachment")) {
        zskel_attachment_t *a;
        if(n!=6) return ZSKEL_SYNTAX;
        bone=find_bone(m,t[2]); if(bone<0) return ZSKEL_NOT_FOUND;
        if(m->num_attachments==ZSKEL_MAX_ATTACHMENTS) return ZSKEL_LIMIT;
        for(i=0;i<m->num_attachments;i++) if(!strcmp(m->attachments[i].name,t[1])) return ZSKEL_INVALID;
        a=&m->attachments[m->num_attachments++]; a->bone=bone;
        if(!copy_string(a->name,sizeof(a->name),t[1]) || !*t[1]) return ZSKEL_SYNTAX;
        for(i=0;i<3;i++) if(!number(t[3+i],&a->offset[i])) return ZSKEL_SYNTAX;
    } else if(!strcmp(t[0],"hitbox")) {
        zskel_hitbox_t *h; int group;
        if(n!=9 || !integer(t[1],&group)) return ZSKEL_SYNTAX;
        bone=find_bone(m,t[2]); if(bone<0) return ZSKEL_NOT_FOUND;
        if(m->num_hitboxes==ZSKEL_MAX_HITBOXES) return ZSKEL_LIMIT;
        h=&m->hitboxes[m->num_hitboxes++]; h->bone=bone; h->group=group;
        for(i=0;i<3;i++) if(!number(t[3+i],&h->mins[i]) || !number(t[6+i],&h->maxs[i]) || h->mins[i]>h->maxs[i]) return ZSKEL_SYNTAX;
    } else if(!strcmp(t[0],"controller")) {
        zskel_controller_t *c;
        if(n!=6 || !integer(t[1],&id) || id>3) return ZSKEL_SYNTAX;
        bone=find_bone(m,t[2]); if(bone<0) return ZSKEL_NOT_FOUND;
        c=&m->controllers[id]; c->bone=bone; c->enabled=1;
        if(!strcmp(t[3],"pitch")) c->axis=1;
        else if(!strcmp(t[3],"yaw")) c->axis=2;
        else if(!strcmp(t[3],"roll")) c->axis=0;
        else return ZSKEL_SYNTAX;
        if(!number(t[4],&c->min_degrees) || !number(t[5],&c->max_degrees) || c->min_degrees>c->max_degrees) return ZSKEL_SYNTAX;
    } else if(!strcmp(t[0],"bodygroup")) {
        zskel_bodygroup_t *g;
        if(n<3) return ZSKEL_SYNTAX;
        if(n-2>ZSKEL_MAX_BODY_CHOICES || m->num_bodygroups==ZSKEL_MAX_BODYGROUPS) return ZSKEL_LIMIT;
        for(i=0;i<m->num_bodygroups;i++) if(!strcmp(t[1],m->bodygroups[i].name)) return ZSKEL_INVALID;
        g=&m->bodygroups[m->num_bodygroups++]; g->count=n-2;
        if(!copy_string(g->name,sizeof(g->name),t[1]) || !*t[1]) return ZSKEL_SYNTAX;
        for(i=2;i<n;i++) {
            int j,found=-1;
            for(j=0;j<m->num_meshes;j++) if(!strcmp(t[i],m->meshes[j].name)) {
                if(found>=0) return ZSKEL_INVALID;
                found=j;
            }
            if(found<0) return ZSKEL_NOT_FOUND;
            g->meshes[i-2]=found;
        }
    } else if(!strcmp(t[0],"ragdoll")) {
        /* physics shapes: read by the engine (r_skel.c), nothing to evaluate here */
    } else if(!strcmp(t[0],"lod")) {
        if(n!=3 || !integer(t[1],&id) || id<1 || id>2 || !*t[2]) return ZSKEL_SYNTAX;
        if(!copy_string(m->lod[id-1],sizeof(m->lod[0]),t[2])) return ZSKEL_LIMIT;
    } else return ZSKEL_SYNTAX;
    return ZSKEL_OK;
}
int zskel_parse_zsk(const char *text, zskel_model_t *m)
{
    zskel_model_t *copy; int status=ZSKEL_OK;
    if(!text || !m) return ZSKEL_INVALID;
    copy=(zskel_model_t *)malloc(sizeof(*copy)); if(!copy) return ZSKEL_NOMEM;
    *copy=*m;
    while(*text) {
        char line[4096],*t[64]; size_t len=0; int n;
        while(text[len] && text[len]!='\n' && len<sizeof(line)-1) len++;
        if(len==sizeof(line)-1 && text[len] && text[len]!='\n') { status=ZSKEL_LIMIT; break; }
        memcpy(line,text,len); line[len]=0; text+=len; if(*text=='\n') text++;
        n=tokens(line,t); if(n<0) { status=ZSKEL_SYNTAX; break; }
        status=parse_line(copy,n,t); if(status!=ZSKEL_OK) break;
    }
    if(status==ZSKEL_OK) *m=*copy;
    free(copy); return status;
}

int zskel_events_between(const zskel_model_t *m, int seq, double t0, double t1, zskel_event_fn cb, void *user)
{
    const zskel_sequence_t *s; double duration,base[ZSKEL_MAX_EVENTS],cycle[ZSKEL_MAX_EVENTS],next[ZSKEL_MAX_EVENTS];
    unsigned left[ZSKEL_MAX_EVENTS],total=0; int i;
    if(!m || !cb || seq<0 || seq>=m->num_sequences || !isfinite(t0) || !isfinite(t1)) return ZSKEL_INVALID;
    if(t0==t1) return ZSKEL_OK;
    s=&m->sequences[seq]; duration=s->num_frames;
    /* Work in frame units so repeated fractional periods do not accumulate
     * rounding errors (e.g. 0.1 + 0.2 > 0.3 in seconds). */
    t0*=s->fps; t1*=s->fps;
    if(!isfinite(t0) || !isfinite(t1) || fabs(t0)>281474976710656.0 || fabs(t1)>281474976710656.0) return ZSKEL_LIMIT;
    if(t0>t1) {
        if(!s->loop) return ZSKEL_INVALID;
        t1+=(floor((t0-t1)/duration)+1)*duration;
    }
    for(i=0;i<m->num_events;i++) {
        double count;
        left[i]=0; base[i]=m->events[i].frame; cycle[i]=0; next[i]=base[i];
        if(m->events[i].sequence!=seq) continue;
        if(!s->loop) { if(base[i]>t0 && base[i]<=t1) left[i]=1; }
        else {
            cycle[i]=floor((t0-base[i])/duration)+1;
            next[i]=base[i]+cycle[i]*duration;
            if(next[i]<=t0) { cycle[i]++; next[i]=base[i]+cycle[i]*duration; }
            if(next[i]>t1) continue;
            count=floor((t1-next[i])/duration)+1;
            if(count>1000000) return ZSKEL_LIMIT;
            /* Recheck boundaries using the same expression as callback timestamps. */
            if(base[i]+(cycle[i]+count-1)*duration>t1) count--;
            if(base[i]+(cycle[i]+count)*duration<=t1) count++;
            left[i]=(unsigned)count;
        }
        if(left[i]>1000000-total) return ZSKEL_LIMIT;
        total+=left[i];
    }
    while(total--) {
        int best=-1;
        for(i=0;i<m->num_events;i++) if(left[i] && (best<0 || next[i]<next[best])) best=i;
        if(best<0) return ZSKEL_INVALID;
        cb(&m->events[best],next[best]/s->fps,user);
        left[best]--; cycle[best]++; next[best]=base[best]+cycle[best]*duration;
    }
    return ZSKEL_OK;
}
