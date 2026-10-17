/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
Copyright (C) 2007-2008 Kristian Duske
Copyright (C) 2010-2014 QuakeSpasm developers

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/

#include "quakedef.h"
#include "zero.h"
extern cvar_t z_batchparticles, z_partstress;

#define ABSOLUTE_MAX_PARTICLES	32768		// default max # of particles at one time
#define ABSOLUTE_MIN_PARTICLES	512		// no fewer than this no matter what's
										//  on the command line
#define DEFAULT_NUM_PARTICLES	16384

static int	ramp1[8] = {0x6f, 0x6d, 0x6b, 0x69, 0x67, 0x65, 0x63, 0x61};
static int	ramp2[8] = {0x6f, 0x6e, 0x6d, 0x6c, 0x6b, 0x6a, 0x68, 0x66};
static int	ramp3[8] = {0x6d, 0x6b, 6, 5, 4, 3};

static particle_t	*active_particles, *free_particles, *particles;

static int	r_numparticles;

static gltexture_t *particletexture, *particletexture1, *particletexture2, *particletexture3; //johnfitz
static gltexture_t *particletexture4; /* Zero: chunky 8x8 pixel disc for z_fx_style 0 */
extern cvar_t z_fx_style;
static float texturescalefactor; //johnfitz -- compensate for apparent size of different particle textures

cvar_t	r_particles = {"r_particles","1", CVAR_ARCHIVE}; //johnfitz
cvar_t	r_quadparticles = {"r_quadparticles","1", CVAR_ARCHIVE}; //johnfitz

/*
===============
R_ParticleTextureLookup -- johnfitz -- generate nice antialiased 32x32 circle for particles
===============
*/
int R_ParticleTextureLookup (int x, int y, int sharpness)
{
	int r; //distance from point x,y to circle origin, squared
	int a; //alpha value to return

	x -= 16;
	y -= 16;
	r = x * x + y * y;
	r = r > 255 ? 255 : r;
	a = sharpness * (255 - r);
	a = q_min(a,255);
	return a;
}

/*
===============
R_InitParticleTextures -- johnfitz -- rewritten
===============
*/
void R_InitParticleTextures (void)
{
	int			x,y;
	static byte	particle1_data[64*64*4];
	static byte	particle2_data[2*2*4];
	static byte	particle3_data[64*64*4];
	byte		*dst;

	// particle texture 1 -- circle
	dst = particle1_data;
	for (x=0 ; x<64 ; x++)
		for (y=0 ; y<64 ; y++)
		{
			*dst++ = 255;
			*dst++ = 255;
			*dst++ = 255;
			*dst++ = R_ParticleTextureLookup(x, y, 8);
		}
	particletexture1 = TexMgr_LoadImage (NULL, "particle1", 64, 64, SRC_RGBA, particle1_data, "", (src_offset_t)particle1_data, TEXPREF_PERSIST | TEXPREF_ALPHA | TEXPREF_LINEAR);

	// particle texture 2 -- square
	dst = particle2_data;
	for (x=0 ; x<2 ; x++)
		for (y=0 ; y<2 ; y++)
		{
			*dst++ = 255;
			*dst++ = 255;
			*dst++ = 255;
			*dst++ = x || y ? 0 : 255;
		}
	particletexture2 = TexMgr_LoadImage (NULL, "particle2", 2, 2, SRC_RGBA, particle2_data, "", (src_offset_t)particle2_data, TEXPREF_PERSIST | TEXPREF_ALPHA | TEXPREF_NEAREST);

	// particle texture 3 -- blob
	dst = particle3_data;
	for (x=0 ; x<64 ; x++)
		for (y=0 ; y<64 ; y++)
		{
			*dst++ = 255;
			*dst++ = 255;
			*dst++ = 255;
			*dst++ = R_ParticleTextureLookup(x, y, 2);
		}
	particletexture3 = TexMgr_LoadImage (NULL, "particle3", 64, 64, SRC_RGBA, particle3_data, "", (src_offset_t)particle3_data, TEXPREF_PERSIST | TEXPREF_ALPHA | TEXPREF_LINEAR);

	// Zero: particle texture 4 -- chunky pixel disc, hard edges, no filtering.
	// Keeps round smoke/flash shapes but reads as Quake-era pixels, not vector dots.
	{
		static byte	particle4_data[8*8*4];
		dst = particle4_data;
		for (x=0 ; x<8 ; x++)
			for (y=0 ; y<8 ; y++)
			{
				float dx = x - 3.5f, dy = y - 3.5f;
				*dst++ = 255;
				*dst++ = 255;
				*dst++ = 255;
				*dst++ = (dx*dx + dy*dy < 9.0f) ? 255 : 0;	/* 8x8 octagon-ish disc */
			}
		particletexture4 = TexMgr_LoadImage (NULL, "particle4", 8, 8, SRC_RGBA, particle4_data, "", (src_offset_t)particle4_data, TEXPREF_PERSIST | TEXPREF_ALPHA | TEXPREF_NEAREST);
	}

	//set default
	particletexture = particletexture1;
	texturescalefactor = 1.27;
	Zero_FxStyleParticles ();
}

/*
===============
R_SetParticleTexture_f -- johnfitz
===============
*/
static void R_SetParticleTexture_f (cvar_t *var)
{
	switch ((int)(r_particles.value))
	{
	case 1:
		/* Zero: z_fx_style 0 = pixel look (hard 8x8 disc), 1 = smooth filtered dot */
		particletexture = (z_fx_style.value || !particletexture4) ? particletexture1 : particletexture4;
		texturescalefactor = 1.27;
		break;
	case 2:
		particletexture = particletexture2;
		texturescalefactor = 1.0;
		break;
//	case 3:
//		particletexture = particletexture3;
//		texturescalefactor = 1.5;
//		break;
	}
}

/* Zero: re-pick the particle texture after z_fx_style changes */
void Zero_FxStyleParticles (void)
{
	if (particletexture1)
		R_SetParticleTexture_f (&r_particles);
}

/*
===============
R_InitParticles
===============
*/
void R_InitParticles (void)
{
	int		i;

	i = COM_CheckParm ("-particles");

	if (i && i < com_argc - 1)
	{
		r_numparticles = atoi(com_argv[i + 1]);
		if (r_numparticles < ABSOLUTE_MIN_PARTICLES)
			r_numparticles = ABSOLUTE_MIN_PARTICLES;
		else if (r_numparticles > ABSOLUTE_MAX_PARTICLES)
			r_numparticles = ABSOLUTE_MAX_PARTICLES;
	}
	else
	{
		r_numparticles = DEFAULT_NUM_PARTICLES;
	}

	particles = (particle_t *)
			Hunk_AllocName (r_numparticles * sizeof(particle_t), "particles");

	Cvar_RegisterVariable (&r_particles); //johnfitz
	Cvar_SetCallback (&r_particles, R_SetParticleTexture_f);
	Cvar_RegisterVariable (&r_quadparticles); //johnfitz
	Cvar_RegisterVariable (&z_batchparticles);	// Zero
	Cvar_RegisterVariable (&z_partstress);	// Zero

	R_InitParticleTextures (); //johnfitz
}

/*
===============
R_EntityParticles
===============
*/
static vec3_t	avelocities[NUMVERTEXNORMALS];
static float	beamlength = 16;

void R_EntityParticles (entity_t *ent)
{
	int		i;
	particle_t	*p;
	float		angle;
	float		sp, sy, cp, cy;
//	float		sr, cr;
//	int		count;
	vec3_t		forward;
	float		dist;

	dist = 64;
//	count = 50;

	if (!avelocities[0][0])
	{
		for (i = 0; i < NUMVERTEXNORMALS; i++)
		{
			avelocities[i][0] = (rand() & 255) * 0.01;
			avelocities[i][1] = (rand() & 255) * 0.01;
			avelocities[i][2] = (rand() & 255) * 0.01;
		}
	}

	for (i = 0; i < NUMVERTEXNORMALS; i++)
	{
		angle = cl.time * avelocities[i][0];
		sy = sin(angle);
		cy = cos(angle);
		angle = cl.time * avelocities[i][1];
		sp = sin(angle);
		cp = cos(angle);
		angle = cl.time * avelocities[i][2];
	//	sr = sin(angle);
	//	cr = cos(angle);

		forward[0] = cp*cy;
		forward[1] = cp*sy;
		forward[2] = -sp;

		if (!free_particles)
			return;
		if (Zero_ParticleSkip ())	// Zero: scaled particle budget
			continue;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->die = cl.time + 0.01;
		p->color = 0x6f;
		p->type = pt_explode;

		p->org[0] = ent->origin[0] + r_avertexnormals[i][0]*dist + forward[0]*beamlength;
		p->org[1] = ent->origin[1] + r_avertexnormals[i][1]*dist + forward[1]*beamlength;
		p->org[2] = ent->origin[2] + r_avertexnormals[i][2]*dist + forward[2]*beamlength;
	}
}

/*
===============
R_ClearParticles
===============
*/
void R_ClearParticles (void)
{
	int		i;

	free_particles = &particles[0];
	active_particles = NULL;

	for (i=0 ;i<r_numparticles ; i++)
		particles[i].next = &particles[i+1];
	particles[r_numparticles-1].next = NULL;
}

/*
===============
R_ReadPointFile_f
===============
*/
void R_ReadPointFile_f (void)
{
	FILE	*f;
	vec3_t	org;
	int		r;
	int		c;
	particle_t	*p;
	char	name[MAX_QPATH];

	if (cls.state != ca_connected)
		return;			// need an active map.

	q_snprintf (name, sizeof(name), "maps/%s.pts", cl.mapname);

	COM_FOpenFile (name, &f, NULL);
	if (!f)
	{
		Con_Printf ("couldn't open %s\n", name);
		return;
	}

	Con_Printf ("Reading %s...\n", name);
	c = 0;
	org[0] = org[1] = org[2] = 0; // silence pesky compiler warnings
	for ( ;; )
	{
		r = fscanf (f,"%f %f %f\n", &org[0], &org[1], &org[2]);
		if (r != 3)
			break;
		c++;

		if (!free_particles)
		{
			Con_Printf ("Not enough free particles\n");
			break;
		}
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->die = 99999;
		p->color = (-c)&15;
		p->type = pt_static;
		VectorCopy (vec3_origin, p->vel);
		VectorCopy (org, p->org);
	}

	fclose (f);
	Con_Printf ("%i points read\n", c);
}

/*
===============
R_ParseParticleEffect

Parse an effect out of the server message
===============
*/
void R_ParseParticleEffect (void)
{
	vec3_t		org, dir;
	int			i, count, msgcount, color;

	for (i=0 ; i<3 ; i++)
		org[i] = MSG_ReadCoord (cl.protocolflags);
	for (i=0 ; i<3 ; i++)
		dir[i] = MSG_ReadChar () * (1.0/16);
	msgcount = MSG_ReadByte ();
	color = MSG_ReadByte ();

	if (msgcount == 255)
		count = 1024;
	else
		count = msgcount;

	R_RunParticleEffect (org, dir, color, count);
}

/*
===============
R_IsParticleAdditive -- Zero: determines whether particle renders with additive blend
===============
*/
static qboolean R_IsParticleAdditive (const particle_t *p)
{
	if (p->type == pt_boom_smoke)
		return false;
	if (z_addparticles.value)
		return true;
	if (p->type == pt_boom_flash || p->type == pt_boom_spark || p->type == pt_boom_trail)
		return true;
	return false;
}

/*
===============
R_BoomExplosion -- Zero: Half-Life style explosion (core flash, sparks with trails, smoke)
===============
*/
void R_BoomExplosion (const vec3_t org, qboolean is_tar)
{
	int			i, num_flash, num_sparks, num_smoke, tier;
	particle_t	*p;

	tier = (int)z_boom.value;
	if (tier <= 0)
		return;

	num_flash = (tier >= 2) ? 2 : 1;
	num_sparks = (tier >= 2) ? 28 : 12;
	num_smoke = (tier >= 2) ? 10 : 5;
	/* Zero (Claude review): with square particles (r_particles 2, low tiers) smoke puffs
	   read as grey tiles, so they are left out there */
	{
		extern cvar_t r_particles;
		if (r_particles.value == 2)
			num_smoke = 0;
	}

	/* 1. Core flash: bright additive quad expanding and fading in ~0.10s */
	for (i = 0; i < num_flash; i++)
	{
		if (!free_particles)
			break;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->type = pt_boom_flash;
		p->die = cl.time + 0.10f + i * 0.02f;
		p->ramp = 0.0f;
		VectorCopy (org, p->org);
		if (i > 0)
		{
			p->org[0] += (rand() & 7) - 3.5f;
			p->org[1] += (rand() & 7) - 3.5f;
			p->org[2] += (rand() & 7) - 3.5f;
		}
		VectorCopy (vec3_origin, p->vel);
		p->color = is_tar ? 150 : 224;
	}

	/* 2. Sparks: fast, gravity-affected particles with trails */
	for (i = 0; i < num_sparks; i++)
	{
		float yaw, pitch, speed;
		vec3_t dir;

		if (!free_particles)
			break;
		if (Zero_ParticleSkip ())
			continue;

		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->type = pt_boom_spark;
		p->die = cl.time + 0.45f + (rand() % 30) * 0.01f;
		p->ramp = 0.0f;

		p->org[0] = org[0] + ((rand() & 7) - 3.5f);
		p->org[1] = org[1] + ((rand() & 7) - 3.5f);
		p->org[2] = org[2] + ((rand() & 7) - 3.5f);

		yaw = (rand() & 255) * (2.0f * M_PI / 256.0f);
		pitch = ((rand() & 255) / 256.0f - 0.5f) * M_PI;
		dir[0] = cos (pitch) * cos (yaw);
		dir[1] = cos (pitch) * sin (yaw);
		dir[2] = sin (pitch);
		if (dir[2] < -0.2f && (rand() & 1))
			dir[2] = -dir[2];

		speed = 220.0f + (rand() % 240);
		VectorScale (dir, speed, p->vel);

		if (is_tar)
			p->color = 150 + (rand() % 6);
		else
			p->color = 224 + (rand() % 6);
	}

	/* 3. Smoke: slow rising, expanding, alpha-fading dark particles */
	for (i = 0; i < num_smoke; i++)
	{
		float ang, hspeed;

		if (!free_particles)
			break;
		if (Zero_ParticleSkip ())
			continue;

		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->type = pt_boom_smoke;
		p->die = cl.time + 0.85f + (rand() % 25) * 0.02f;
		p->ramp = 0.0f;

		p->org[0] = org[0] + ((rand() % 24) - 12);
		p->org[1] = org[1] + ((rand() % 24) - 12);
		p->org[2] = org[2] + ((rand() % 16) - 4);

		ang = (rand() & 255) * (2.0f * M_PI / 256.0f);
		hspeed = 15.0f + (rand() % 35);
		p->vel[0] = cos (ang) * hspeed;
		p->vel[1] = sin (ang) * hspeed;
		p->vel[2] = 40.0f + (rand() % 45);

		if (is_tar)
			p->color = 155 + (rand() % 4);
		else
			p->color = 4 + (rand() % 4);	/* darker grey: light grey read as cotton balls */
	}
}

/*
===============
R_ParticleExplosion
===============
*/
void R_ParticleExplosion (vec3_t org)
{
	int			i, j;
	particle_t	*p;

	int		classic = 1024;
	if (z_boom.value >= 1)
	{
		/* Zero (Claude review): the new layers are added ON TOP of the classic
		   Quake burst, which stays (thinner) because it is the signature look */
		R_BoomExplosion (org, false);
		classic = (z_boom.value >= 2) ? 512 : 256;
	}

	for (i=0 ; i<classic ; i++)
	{
		if (!free_particles)
			return;
		if (Zero_ParticleSkip ())	// Zero: scaled particle budget
			continue;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->die = cl.time + 5;
		p->color = ramp1[0];
		p->ramp = rand()&3;
		if (i & 1)
		{
			p->type = pt_explode;
			for (j=0 ; j<3 ; j++)
			{
				p->org[j] = org[j] + ((rand()%32)-16);
				p->vel[j] = (rand()%512)-256;
			}
		}
		else
		{
			p->type = pt_explode2;
			for (j=0 ; j<3 ; j++)
			{
				p->org[j] = org[j] + ((rand()%32)-16);
				p->vel[j] = (rand()%512)-256;
			}
		}
	}
}

/*
===============
R_ParticleExplosion2
===============
*/
void R_ParticleExplosion2 (vec3_t org, int colorStart, int colorLength)
{
	int			i, j;
	particle_t	*p;
	int			colorMod = 0;

	for (i=0; i<512; i++)
	{
		if (!free_particles)
			return;
		if (Zero_ParticleSkip ())	// Zero: scaled particle budget
			continue;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->die = cl.time + 0.3;
		p->color = colorStart + (colorMod % colorLength);
		colorMod++;

		p->type = pt_blob;
		for (j=0 ; j<3 ; j++)
		{
			p->org[j] = org[j] + ((rand()%32)-16);
			p->vel[j] = (rand()%512)-256;
		}
	}
}

/*
===============
R_BlobExplosion
===============
*/
void R_BlobExplosion (vec3_t org)
{
	int			i, j;
	particle_t	*p;

	int		classic = 1024;
	if (z_boom.value >= 1)
	{
		/* Zero (Claude review): the new layers are added ON TOP of the classic
		   Quake burst, which stays (thinner) because it is the signature look */
		R_BoomExplosion (org, true);
		classic = (z_boom.value >= 2) ? 512 : 256;
	}

	for (i=0 ; i<classic ; i++)
	{
		if (!free_particles)
			return;
		if (Zero_ParticleSkip ())	// Zero: scaled particle budget
			continue;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		p->die = cl.time + 1 + (rand()&8)*0.05;

		if (i & 1)
		{
			p->type = pt_blob;
			p->color = 66 + rand()%6;
			for (j=0 ; j<3 ; j++)
			{
				p->org[j] = org[j] + ((rand()%32)-16);
				p->vel[j] = (rand()%512)-256;
			}
		}
		else
		{
			p->type = pt_blob2;
			p->color = 150 + rand()%6;
			for (j=0 ; j<3 ; j++)
			{
				p->org[j] = org[j] + ((rand()%32)-16);
				p->vel[j] = (rand()%512)-256;
			}
		}
	}
}

/*
===============
R_RunParticleEffect
===============
*/
void R_RunParticleEffect (vec3_t org, vec3_t dir, int color, int count)
{
	int			i, j;
	particle_t	*p;

	for (i=0 ; i<count ; i++)
	{
		if (!free_particles)
			return;
		if (Zero_ParticleSkip ())	// Zero: scaled particle budget
			continue;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		if (count == 1024)
		{	// rocket explosion
			p->die = cl.time + 5;
			p->color = ramp1[0];
			p->ramp = rand()&3;
			if (i & 1)
			{
				p->type = pt_explode;
				for (j=0 ; j<3 ; j++)
				{
					p->org[j] = org[j] + ((rand()%32)-16);
					p->vel[j] = (rand()%512)-256;
				}
			}
			else
			{
				p->type = pt_explode2;
				for (j=0 ; j<3 ; j++)
				{
					p->org[j] = org[j] + ((rand()%32)-16);
					p->vel[j] = (rand()%512)-256;
				}
			}
		}
		else
		{
			p->die = cl.time + 0.1*(rand()%5);
			p->color = (color&~7) + (rand()&7);
			p->type = pt_slowgrav;
			for (j=0 ; j<3 ; j++)
			{
				p->org[j] = org[j] + ((rand()&15)-8);
				p->vel[j] = dir[j]*15;// + (rand()%300)-150;
			}
		}
	}
}

/*
===============
R_LavaSplash
===============
*/
void R_LavaSplash (vec3_t org)
{
	int			i, j, k;
	particle_t	*p;
	float		vel;
	vec3_t		dir;

	for (i=-16 ; i<16 ; i++)
		for (j=-16 ; j<16 ; j++)
			for (k=0 ; k<1 ; k++)
			{
				if (!free_particles)
					return;
				if (Zero_ParticleSkip ())	// Zero: scaled particle budget
					continue;
				p = free_particles;
				free_particles = p->next;
				p->next = active_particles;
				active_particles = p;

				p->die = cl.time + 2 + (rand()&31) * 0.02;
				p->color = 224 + (rand()&7);
				p->type = pt_slowgrav;

				dir[0] = j*8 + (rand()&7);
				dir[1] = i*8 + (rand()&7);
				dir[2] = 256;

				p->org[0] = org[0] + dir[0];
				p->org[1] = org[1] + dir[1];
				p->org[2] = org[2] + (rand()&63);

				VectorNormalize (dir);
				vel = 50 + (rand()&63);
				VectorScale (dir, vel, p->vel);
			}
}

/*
===============
R_TeleportSplash
===============
*/
void R_TeleportSplash (vec3_t org)
{
	int			i, j, k;
	particle_t	*p;
	float		vel;
	vec3_t		dir;

	for (i=-16 ; i<16 ; i+=4)
	{
		for (j=-16 ; j<16 ; j+=4)
		{
			for (k=-24 ; k<32 ; k+=4)
			{
				if (!free_particles)
					return;
				if (Zero_ParticleSkip ())	// Zero: scaled particle budget
					continue;
				p = free_particles;
				free_particles = p->next;
				p->next = active_particles;
				active_particles = p;

				p->die = cl.time + 0.2 + (rand()&7) * 0.02;
				p->color = 7 + (rand()&7);
				p->type = pt_slowgrav;

				dir[0] = j*8;
				dir[1] = i*8;
				dir[2] = k*8;

				p->org[0] = org[0] + i + (rand()&3);
				p->org[1] = org[1] + j + (rand()&3);
				p->org[2] = org[2] + k + (rand()&3);

				VectorNormalize (dir);
				vel = 50 + (rand()&63);
				VectorScale (dir, vel, p->vel);
			}
		}
	}
}

/*
===============
R_RocketTrail

FIXME -- rename function and use #defined types instead of numbers
===============
*/
void R_RocketTrail (vec3_t start, vec3_t end, int type)
{
	vec3_t		vec;
	float		len;
	int			j;
	particle_t	*p;
	int			dec;
	static int	tracercount;

	VectorSubtract (end, start, vec);
	len = VectorNormalize (vec);
	if (type < 128)
		dec = 3;
	else
	{
		dec = 1;
		type -= 128;
	}
	if (z_particles.value > 0 && z_particles.value < 1)	// Zero: sparser trails
		dec = (int)(dec / z_particles.value + 0.5f);

	while (len > 0)
	{
		len -= dec;

		if (!free_particles)
			return;
		p = free_particles;
		free_particles = p->next;
		p->next = active_particles;
		active_particles = p;

		VectorCopy (vec3_origin, p->vel);
		p->die = cl.time + 2;

		switch (type)
		{
			case 0:	// rocket trail
				p->ramp = (rand()&3);
				p->color = ramp3[(int)p->ramp];
				p->type = pt_fire;
				for (j=0 ; j<3 ; j++)
					p->org[j] = start[j] + ((rand()%6)-3);
				break;

			case 1:	// smoke smoke
				p->ramp = (rand()&3) + 2;
				p->color = ramp3[(int)p->ramp];
				p->type = pt_fire;
				for (j=0 ; j<3 ; j++)
					p->org[j] = start[j] + ((rand()%6)-3);
				break;

			case 2:	// blood
				p->type = pt_grav;
				p->color = 67 + (rand()&3);
				for (j=0 ; j<3 ; j++)
					p->org[j] = start[j] + ((rand()%6)-3);
				break;

			case 3:
			case 5:	// tracer
				p->die = cl.time + 0.5;
				p->type = pt_static;
				if (type == 3)
					p->color = 52 + ((tracercount&4)<<1);
				else
					p->color = 230 + ((tracercount&4)<<1);

				tracercount++;

				VectorCopy (start, p->org);
				if (tracercount & 1)
				{
					p->vel[0] = 30*vec[1];
					p->vel[1] = 30*-vec[0];
				}
				else
				{
					p->vel[0] = 30*-vec[1];
					p->vel[1] = 30*vec[0];
				}
				break;

			case 4:	// slight blood
				p->type = pt_grav;
				p->color = 67 + (rand()&3);
				for (j=0 ; j<3 ; j++)
					p->org[j] = start[j] + ((rand()%6)-3);
				len -= 3;
				break;

			case 6:	// voor trail
				p->color = 9*16 + 8 + (rand()&3);
				p->type = pt_static;
				p->die = cl.time + 0.3;
				for (j=0 ; j<3 ; j++)
					p->org[j] = start[j] + ((rand()&15)-8);
				break;
		}

		VectorAdd (start, vec, start);
	}
}

/*
===============
CL_RunParticles -- johnfitz -- all the particle behavior, separated from R_DrawParticles
===============
*/
void R_ParticleStress (void);
void CL_RunParticles (void)
{
	particle_t		*p, *kill;
	int				i;
	float			time1, time2, time3, dvel, frametime, grav;
	extern	cvar_t	sv_gravity;

	R_ParticleStress ();	// Zero

	frametime = cl.time - cl.oldtime;
	time3 = frametime * 15;
	time2 = frametime * 10;
	time1 = frametime * 5;
	grav = frametime * sv_gravity.value * 0.05;
	dvel = 4*frametime;

	for ( ;; )
	{
		kill = active_particles;
		if (kill && kill->die < cl.time)
		{
			active_particles = kill->next;
			kill->next = free_particles;
			free_particles = kill;
			continue;
		}
		break;
	}

	for (p=active_particles ; p ; p=p->next)
	{
		for ( ;; )
		{
			kill = p->next;
			if (kill && kill->die < cl.time)
			{
				p->next = kill->next;
				kill->next = free_particles;
				free_particles = kill;
				continue;
			}
			break;
		}

		p->org[0] += p->vel[0]*frametime;
		p->org[1] += p->vel[1]*frametime;
		p->org[2] += p->vel[2]*frametime;

		switch (p->type)
		{
		case pt_static:
			break;
		case pt_fire:
			p->ramp += time1;
			if (p->ramp >= 6)
				p->die = -1;
			else
				p->color = ramp3[(int)p->ramp];
			p->vel[2] += grav;
			break;

		case pt_explode:
			p->ramp += time2;
			if (p->ramp >=8)
				p->die = -1;
			else
				p->color = ramp1[(int)p->ramp];
			for (i=0 ; i<3 ; i++)
				p->vel[i] += p->vel[i]*dvel;
			p->vel[2] -= grav;
			break;

		case pt_explode2:
			p->ramp += time3;
			if (p->ramp >=8)
				p->die = -1;
			else
				p->color = ramp2[(int)p->ramp];
			for (i=0 ; i<3 ; i++)
				p->vel[i] -= p->vel[i]*frametime;
			p->vel[2] -= grav;
			break;

		case pt_blob:
			for (i=0 ; i<3 ; i++)
				p->vel[i] += p->vel[i]*dvel;
			p->vel[2] -= grav;
			break;

		case pt_blob2:
			for (i=0 ; i<2 ; i++)
				p->vel[i] -= p->vel[i]*dvel;
			p->vel[2] -= grav;
			break;

		case pt_grav:
		case pt_slowgrav:
			p->vel[2] -= grav;
			break;

		case pt_boom_flash:
			p->ramp += frametime;
			if (p->ramp >= 0.12f)
				p->die = -1;
			break;

		case pt_boom_spark:
			p->ramp += frametime;
			p->vel[2] -= grav * 1.3f;
			p->vel[0] -= p->vel[0] * frametime * 0.6f;
			p->vel[1] -= p->vel[1] * frametime * 0.6f;
			if (free_particles && (rand() & 3) <= 1)
			{
				particle_t *tr = free_particles;
				free_particles = tr->next;
				tr->next = active_particles;
				active_particles = tr;

				tr->type = pt_boom_trail;
				tr->die = cl.time + 0.12f + (rand() & 7) * 0.01f;
				tr->ramp = 0.0f;
				VectorCopy (p->org, tr->org);
				VectorScale (p->vel, 0.15f, tr->vel);
				tr->color = (p->color > 224 && p->color < 232) ? (p->color + 2) : p->color;
			}
			if (p->color >= 224 && p->color <= 236)
			{
				if (p->ramp > 0.25f && p->color < 232)
					p->color += 1;
			}
			break;

		case pt_boom_trail:
			p->ramp += frametime;
			p->vel[2] -= grav * 0.3f;
			break;

		case pt_boom_smoke:
			p->ramp += frametime;
			p->vel[2] += frametime * 20.0f;
			p->vel[0] -= p->vel[0] * frametime * 1.2f;
			p->vel[1] -= p->vel[1] * frametime * 1.2f;
			break;
		}
	}
}

/*
===============
R_DrawParticles -- johnfitz -- moved all non-drawing code to CL_RunParticles
===============
*/
/*
===============
R_GetParticleGeometry -- Zero: calculates particle size, centered origin, and RGBA
===============
*/
static void R_GetParticleGeometry (const particle_t *p, float dist, qboolean quads, const vec3_t up, const vec3_t right, float *out_scale, vec3_t out_org, GLubyte out_rgba[4])
{
	float base_scale, pscale;
	GLubyte *c;
	float alpha = 1.0f;

	base_scale = (dist < 20) ? 1.08f : 1.0f + dist * 0.004f;
	if (quads)
		base_scale /= 2.0f;
	base_scale *= texturescalefactor;

	c = (GLubyte *) &d_8to24table[(int)p->color & 255];
	out_rgba[0] = c[0];
	out_rgba[1] = c[1];
	out_rgba[2] = c[2];
	out_rgba[3] = 255;

	VectorCopy (p->org, out_org);

	switch (p->type)
	{
	case pt_boom_flash:
	{
		float f = CLAMP (0.0f, (p->die - cl.time) / 0.10f, 1.0f);
		pscale = base_scale * (24.0f - f * 12.0f);
		alpha = f;
		out_rgba[3] = (GLubyte)(alpha * 255);
		/* center quad around origin */
		VectorMA (out_org, -0.5f * pscale, (float *)up, out_org);
		VectorMA (out_org, -0.5f * pscale, (float *)right, out_org);
		*out_scale = pscale;
		return;
	}
	case pt_boom_spark:
	{
		float f = CLAMP (0.0f, (p->die - cl.time) / 0.35f, 1.0f);
		pscale = base_scale * 1.5f;
		alpha = f;
		out_rgba[3] = (GLubyte)(alpha * 255);
		*out_scale = pscale;
		return;
	}
	case pt_boom_trail:
	{
		float f = CLAMP (0.0f, (p->die - cl.time) / 0.12f, 1.0f);
		pscale = base_scale * 1.0f;
		alpha = f * 0.85f;
		out_rgba[3] = (GLubyte)(alpha * 255);
		*out_scale = pscale;
		return;
	}
	case pt_boom_smoke:
	{
		float grow = 2.8f + p->ramp * 5.0f;
		float f = CLAMP (0.0f, (p->die - cl.time) / 0.70f, 1.0f);
		pscale = base_scale * grow;
		alpha = f * 0.5f;
		out_rgba[3] = (GLubyte)(alpha * 255);
		/* center quad around origin */
		VectorMA (out_org, -0.5f * pscale, (float *)up, out_org);
		VectorMA (out_org, -0.5f * pscale, (float *)right, out_org);
		*out_scale = pscale;
		return;
	}
	default:
		*out_scale = base_scale;
		return;
	}
}

static void R_DrawParticles_Immediate (void)	// Zero: original path, kept for z_batchparticles 0
{
	particle_t		*p;
	float			dist, pscale;
	vec3_t			up, right, part_org, p_up, p_right, p_upright;
	GLubyte			rgba[4];
	int				quads, pass;
	qboolean		has_additive = false;
	extern	cvar_t	r_particles;

	if (!r_particles.value)
		return;
	if (!active_particles)
		return;

	VectorScale (vup, 1.5, up);
	VectorScale (vright, 1.5, right);
	quads = r_quadparticles.value != 0;

	GL_Bind (particletexture);
	glEnable (GL_BLEND);
	glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
	glDepthMask (GL_FALSE);

	for (pass = 0; pass < 2; pass++)
	{
		if (pass == 1)
		{
			if (!has_additive)
				break;
			glBlendFunc (GL_SRC_ALPHA, GL_ONE);
			Fog_StartAdditive ();
		}
		else
		{
			glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}

		if (quads)
			glBegin (GL_QUADS);
		else
			glBegin (GL_TRIANGLES);

		for (p = active_particles; p; p = p->next)
		{
			qboolean is_add = R_IsParticleAdditive (p);
			if (pass == 0)
			{
				if (is_add)
				{
					has_additive = true;
					continue;
				}
			}
			else
			{
				if (!is_add)
					continue;
			}

			dist = (p->org[0] - r_origin[0]) * vpn[0]
			     + (p->org[1] - r_origin[1]) * vpn[1]
			     + (p->org[2] - r_origin[2]) * vpn[2];

			R_GetParticleGeometry (p, dist, quads, up, right, &pscale, part_org, rgba);
			glColor4ubv (rgba);

			glTexCoord2f (0, 0);
			glVertex3fv (part_org);

			if (quads)
			{
				glTexCoord2f (0.5f, 0);
				VectorMA (part_org, pscale, up, p_up);
				glVertex3fv (p_up);

				glTexCoord2f (0.5f, 0.5f);
				VectorMA (p_up, pscale, right, p_upright);
				glVertex3fv (p_upright);

				glTexCoord2f (0, 0.5f);
				VectorMA (part_org, pscale, right, p_right);
				glVertex3fv (p_right);
			}
			else
			{
				glTexCoord2f (1, 0);
				VectorMA (part_org, pscale, up, p_up);
				glVertex3fv (p_up);

				glTexCoord2f (0, 1);
				VectorMA (part_org, pscale, right, p_right);
				glVertex3fv (p_right);
			}
		}
		glEnd ();

		if (pass == 1)
		{
			Fog_StopAdditive ();
			glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}
	}

	glDepthMask (GL_TRUE);
	glDisable (GL_BLEND);
	glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
	glColor3f (1, 1, 1);
}


/*
===============
R_DrawParticles -- Zero: batched
Particles are written into one client-side vertex array (GL 1.1, works on any
card) and drawn with a glDrawArrays per ZPART_BATCH particles instead of one
glVertex call per corner. Particles behind the camera or past the fog-cull wall
are skipped before any vertex is written.
===============
*/
#define ZPART_BATCH	1024
typedef struct
{
	float		xyz[3];
	float		st[2];
	GLubyte		rgba[4];
} zpartvert_t;
static zpartvert_t	zpart_verts[ZPART_BATCH * 4];
cvar_t	z_batchparticles = {"z_batchparticles", "1", CVAR_ARCHIVE};
int	zpart_drawn, zpart_skipped;	// last frame statistics (r_speeds style)

static void R_FlushParticleBatch (int numverts, GLenum prim)
{
	if (numverts <= 0)
		return;
	glVertexPointer (3, GL_FLOAT, sizeof(zpartvert_t), zpart_verts[0].xyz);
	glTexCoordPointer (2, GL_FLOAT, sizeof(zpartvert_t), zpart_verts[0].st);
	glColorPointer (4, GL_UNSIGNED_BYTE, sizeof(zpartvert_t), zpart_verts[0].rgba);
	glDrawArrays (prim, 0, numverts);
}

void R_DrawParticles (void)
{
	particle_t	*p;
	float		dist, cull, pscale;
	vec3_t		up, right, part_org;
	GLubyte		rgba[4];
	zpartvert_t	*v;
	int		n, per, quads, nocull, pass;
	qboolean	has_additive = false;
	GLenum		prim;
	extern	cvar_t	r_particles;

	if (!r_particles.value)
		return;
	if (!active_particles)
		return;
	if (!z_batchparticles.value)
	{
		R_DrawParticles_Immediate ();
		return;
	}

	VectorScale (vup, 1.5, up);
	VectorScale (vright, 1.5, right);
	quads = r_quadparticles.value != 0;
	prim = quads ? GL_QUADS : GL_TRIANGLES;
	per = quads ? 4 : 3;
	cull = Zero_FogCullActive () ? Zero_FogCullDist () : 1e30f;
	nocull = (z_batchparticles.value == 2);

	GL_Bind (particletexture);
	glEnable (GL_BLEND);
	glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
	glDepthMask (GL_FALSE);

	GL_ClearBufferBindings ();	// client-side arrays must not read from a bound VBO
	if (GL_ClientActiveTextureFunc)	// review (ChatGPT): texcoord array must target unit 0
		GL_ClientActiveTextureFunc (GL_TEXTURE0_ARB);
	glEnableClientState (GL_VERTEX_ARRAY);
	glEnableClientState (GL_TEXTURE_COORD_ARRAY);
	glEnableClientState (GL_COLOR_ARRAY);

	zpart_drawn = zpart_skipped = 0;

	/* Two-batch rendering:
	   pass 0 = normal blend (smoke + classic particles)
	   pass 1 = additive blend (flash + sparks + trails) */
	for (pass = 0; pass < 2; pass++)
	{
		if (pass == 1)
		{
			if (!has_additive)
				break;
			glBlendFunc (GL_SRC_ALPHA, GL_ONE);
			Fog_StartAdditive ();
		}
		else
		{
			glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}

		n = 0;
		for (p = active_particles; p; p = p->next)
		{
			qboolean is_add = R_IsParticleAdditive (p);
			if (pass == 0)
			{
				if (is_add)
				{
					has_additive = true;
					continue;
				}
			}
			else /* pass == 1 */
			{
				if (!is_add)
					continue;
			}

			dist = (p->org[0] - r_origin[0]) * vpn[0]
			     + (p->org[1] - r_origin[1]) * vpn[1]
			     + (p->org[2] - r_origin[2]) * vpn[2];
			if (!nocull && (dist < -8 || dist > cull))
			{
				if (pass == 0)
					zpart_skipped++;
				continue;
			}

			R_GetParticleGeometry (p, dist, quads, up, right, &pscale, part_org, rgba);

			v = &zpart_verts[n];
			VectorCopy (part_org, v[0].xyz);
			v[0].st[0] = 0; v[0].st[1] = 0;
			VectorMA (part_org, pscale, up, v[1].xyz);
			v[1].st[0] = quads ? 0.5f : 1; v[1].st[1] = 0;
			if (quads)
			{
				VectorMA (v[1].xyz, pscale, right, v[2].xyz);
				v[2].st[0] = 0.5f; v[2].st[1] = 0.5f;
				VectorMA (part_org, pscale, right, v[3].xyz);
				v[3].st[0] = 0; v[3].st[1] = 0.5f;
			}
			else
			{
				VectorMA (part_org, pscale, right, v[2].xyz);
				v[2].st[0] = 0; v[2].st[1] = 1;
			}
			for (; v < &zpart_verts[n + per]; v++)
			{
				v->rgba[0] = rgba[0]; v->rgba[1] = rgba[1]; v->rgba[2] = rgba[2]; v->rgba[3] = rgba[3];
			}

			n += per;
			zpart_drawn++;
			if (n + per > ZPART_BATCH * 4)
			{
				R_FlushParticleBatch (n, prim);
				n = 0;
			}
		}
		R_FlushParticleBatch (n, prim);

		if (pass == 1)
		{
			Fog_StopAdditive ();
			glBlendFunc (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}
	}

	glDisableClientState (GL_COLOR_ARRAY);
	glDisableClientState (GL_TEXTURE_COORD_ARRAY);
	glDisableClientState (GL_VERTEX_ARRAY);

	glDepthMask (GL_TRUE);
	glDisable (GL_BLEND);
	glTexEnvf (GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
	glColor3f (1,1,1);
}

/*
===============
Zero: z_partstress N -- benchmark helper, spawns N explosions 200 units in front
of the camera every frame (start the engine with -particles 32768 to saturate)
===============
*/
cvar_t	z_partstress = {"z_partstress", "0", CVAR_NONE};
void R_ParticleStress (void)
{
	vec3_t	org;
	int	i;
	if (z_partstress.value <= 0 || cls.state != ca_connected)
		return;
	for (i = 0; i < (int)z_partstress.value; i++)
	{
		VectorMA (r_origin, 200, vpn, org);
		org[0] += (rand () % 160) - 80;
		org[1] += (rand () % 160) - 80;
		org[2] += (rand () % 80) - 40;
		R_ParticleExplosion (org);
	}
}

/*
===============
R_DrawParticles_ShowTris -- johnfitz
===============
*/
void R_DrawParticles_ShowTris (void)
{
	particle_t		*p;
	float			scale;
	vec3_t			up, right, p_up, p_right, p_upright;
	extern	cvar_t	r_particles;

	if (!r_particles.value)
		return;

	VectorScale (vup, 1.5, up);
	VectorScale (vright, 1.5, right);

	if (r_quadparticles.value)
	{
		for (p=active_particles ; p ; p=p->next)
		{
			glBegin (GL_TRIANGLE_FAN);

			// hack a scale up to keep particles from disapearing
			scale = (p->org[0] - r_origin[0]) * vpn[0]
				  + (p->org[1] - r_origin[1]) * vpn[1]
				  + (p->org[2] - r_origin[2]) * vpn[2];
			if (scale < 20)
				scale = 1 + 0.08; //johnfitz -- added .08 to be consistent
			else
				scale = 1 + scale * 0.004;

			scale /= 2.0; //quad is half the size of triangle

			scale *= texturescalefactor; //compensate for apparent size of different particle textures

			glVertex3fv (p->org);

			VectorMA (p->org, scale, up, p_up);
			glVertex3fv (p_up);

			VectorMA (p_up, scale, right, p_upright);
			glVertex3fv (p_upright);

			VectorMA (p->org, scale, right, p_right);
			glVertex3fv (p_right);

			glEnd ();
		}
	}
	else
	{
		glBegin (GL_TRIANGLES);
		for (p=active_particles ; p ; p=p->next)
		{
			// hack a scale up to keep particles from disapearing
			scale = (p->org[0] - r_origin[0]) * vpn[0]
				  + (p->org[1] - r_origin[1]) * vpn[1]
				  + (p->org[2] - r_origin[2]) * vpn[2];
			if (scale < 20)
				scale = 1 + 0.08; //johnfitz -- added .08 to be consistent
			else
				scale = 1 + scale * 0.004;

			scale *= texturescalefactor; //compensate for apparent size of different particle textures

			glVertex3fv (p->org);

			VectorMA (p->org, scale, up, p_up);
			glVertex3fv (p_up);

			VectorMA (p->org, scale, right, p_right);
			glVertex3fv (p_right);
		}
		glEnd ();
	}
}


/*
===============
Zero: helpers for z_bench (zero_bench.c) -- the particle lists are static here
===============
*/
int Zero_BenchSpreadParticles (float dt)
{
	particle_t	*p;
	int		count = 0;
	for (p = active_particles; p; p = p->next, count++)
		VectorMA (p->org, dt, p->vel, p->org);
	return count;
}

int Zero_NumParticles (void)
{
	return r_numparticles;
}
