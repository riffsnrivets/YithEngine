/*
Zero Engine -- server behaviour trace (GPL v2 or later)

Step 1 of the SDK plan: freeze what the current QuakeC game does, so the
coming game/engine split can be proven not to change it.

  z_svtrace <name> <frames>   start recording; the server runs with a fixed
                              frame time and a seeded game RNG, and after every
                              server frame one line "frame hash entities" goes to
                              <gamedir>/traces/<name>.txt
  z_svtrace_compare <a> <b>   first frame where two traces differ (or "identical")

The hash covers every active edict's QuakeC fields (position, velocity, think
times, health, frame, ...), so any change in game logic shows up at the frame it
happens. Pair it with a cfg of scripted inputs (+forward, wait, +attack ...).

  z_script <file>   plays a text file from the game folder, one line after the other, with the same
                    fixed frame time and seeded game RNG:
                      wait <n>      let n frames pass
                      ingame [map]  until that map (any map) runs and the player has spawned in it;
                                    the game quits if that takes more than 1000 frames
                      key <name>    press and release a key (menus); real keys are ignored meanwhile
                      anything else is a console command
A cfg cannot do this: a command the game itself issues (changelevel, restart) is queued behind the
rest of the cfg. Here only one line is handed over at a time.
*/

#include "quakedef.h"
#include "zero.h"
#include "zero_gameapi.h"

extern cvar_t	host_framerate;
static FILE	*zt_file;
static cvar_t	zt_detail = {"z_svtrace_detail", "0", CVAR_NONE};	/* frames with per-entity dump */
static int	zt_frames, zt_left;
static float	zt_old_framerate;
static char	zt_name[MAX_QPATH];

/* the game RNG used by QuakeC random(): its own sequence, so client effects
   (which also call rand()) can never change what the game does */
static unsigned int zt_rng = 1;
static qboolean	zt_rng_custom;

float Zero_GameRandom (void)
{
	if (!zt_rng_custom)
		return (rand () & 0x7fff) / ((float) 0x7fff);
	zt_rng = zt_rng * 1103515245u + 12345u;
	return ((zt_rng >> 16) & 0x7fff) / ((float) 0x7fff);
}

/* integer form for engine-side game decisions (monster chase direction in
   sv_move.c): same stream as QuakeC random() while a trace records */
int Zero_GameRandInt (void)
{
	if (!zt_rng_custom)
		return rand ();
	zt_rng = zt_rng * 1103515245u + 12345u;
	return (zt_rng >> 16) & 0x7fff;
}

static unsigned int ZT_Hash (const byte *p, int len, unsigned int h)
{
	int i;
	for (i = 0; i < len; i++)
		h = (h ^ p[i]) * 16777619u;	/* FNV-1a */
	return h;
}

/* While recording, the world waits for the player: how many server frames run
   before the client finishes connecting depends on real time, and monsters that
   already moved in those frames made two runs differ from frame 0. */
static char	*zt_script, *zt_line;	/* the text being played, the next line */
static int	zt_wait, zt_stuck;
static qboolean	zt_ingame, zt_key;
static char	zt_mapname[MAX_QPATH];	/* "ingame <map>" */

qboolean Zero_SvTraceHold (void)
{
	return (zt_file || (zt_script && !isDedicated)) && sv.active && !svs.clients[0].spawned;
}

/* fixed 50 Hz simulation, every random stream seeded */
static void ZT_Fixed (void)
{
	zt_old_framerate = host_framerate.value;
	Cvar_SetValueQuick (&host_framerate, 0.02f);
	zt_rng = 1;
	Zero_GameSetSessionSeed (1);	/* script streams too */
	zt_rng_custom = true;
}

static void ZT_Free (void)
{
	zt_rng_custom = false;
	Cvar_SetValueQuick (&host_framerate, zt_old_framerate);
}

static void ZT_ScriptEnd (const char *why)
{
	free (zt_script);
	zt_script = zt_line = NULL;
	ZT_Free ();
	Con_Printf ("z_script: %s\n", why);
}

/* keys.c: while a script plays, real key presses are dropped */
qboolean Zero_ScriptOwnsKeys (void)
{
	return zt_script && !zt_key;
}

/* host.c, once per frame before the console commands run */
void Zero_ScriptFrame (void)
{
	if (!zt_script)
		return;
	if (zt_ingame)
	{
		if (!sv.active || (zt_mapname[0] && strcmp (zt_mapname, sv.name))
			|| (!isDedicated && (sv.paused || !svs.clients[0].spawned || cls.signon != SIGNONS)))
		{
			if (++zt_stuck > 1000)
			{	/* nobody is there to close the game */
				ZT_ScriptEnd ("stopped, the map did not come up in 1000 frames");
				Cbuf_AddText ("quit\n");
			}
			return;
		}
		zt_ingame = false;
	}
	if (zt_wait > 0 && --zt_wait > 0)
		return;
	while (zt_script && !zt_wait && !zt_ingame)
	{
		char *line = zt_line, *end;
		if (!*line)
		{
			ZT_ScriptEnd ("finished");
			return;
		}
		end = strchr (line, '\n');
		zt_line = end ? end + 1 : line + strlen (line);
		if (end)
			*end = 0;
		while (*line == ' ' || *line == '\t')
			line++;
		if (!*line || !strncmp (line, "//", 2))
			continue;
		if (!strncmp (line, "wait ", 5))
			zt_wait = q_max (1, atoi (line + 5));
		else if (!strcmp (line, "ingame") || !strncmp (line, "ingame ", 7))
		{
			q_strlcpy (zt_mapname, line[6] ? line + 7 : "", sizeof (zt_mapname));
			zt_ingame = true;
			zt_stuck = 0;
		}
		else if (!strncmp (line, "key ", 4))
		{
			int key = Key_StringToKeynum (line + 4);
			if (key < 0)
				Con_Printf ("z_script: no key '%s'\n", line + 4);
			else if (!isDedicated)
			{
				zt_key = true;
				Key_Event (key, true);
				Key_Event (key, false);
				zt_key = false;
			}
		}
		else
		{
			Cbuf_AddText (line);
			Cbuf_AddText ("\n");
		}
	}
}

static void ZT_Script_f (void)
{
	unsigned int	path_id;
	char		*text, *p, *q;

	if (cmd_source != src_command)
		return;
	if (Cmd_Argc () != 2)
	{
		Con_Printf ("z_script <file>\n");
		return;
	}
	if (zt_file || zt_script)
	{
		Con_Printf ("z_script: a trace or a script is already running\n");
		return;
	}
	text = (char *) COM_LoadMallocFile (Cmd_Argv (1), &path_id);
	if (!text)
	{
		Con_Printf ("z_script: can't read %s\n", Cmd_Argv (1));
		return;
	}
	for (p = q = text; *p; p++)
		if (*p != '\r')
			*q++ = *p;
	*q = 0;
	if (!isDedicated)
		Key_ClearStates ();	/* a key held now would never come up again */
	zt_script = zt_line = text;
	zt_wait = 0;
	zt_ingame = false;
	ZT_Fixed ();
}

void Zero_SvTraceFrame (void)
{
	int		i, active = 0;
	unsigned int	h = 2166136261u;
	edict_t		*ent;

	if (!zt_file || !sv.active)
		return;
	for (i = 0; i < sv.num_edicts; i++)
	{
		ent = EDICT_NUM (i);
		if (ent->free)
			continue;
		active++;
		h = ZT_Hash ((const byte *) &i, sizeof (i), h);
		h = ZT_Hash ((const byte *) &ent->v, progs->entityfields * 4, h);
		if (zt_detail.value && zt_frames - zt_left < zt_detail.value)
		{
			/* per-entity and per-field detail, to find what made two traces differ */
			int f;
			fprintf (zt_file, "  e%d %08x %s\n", i, ZT_Hash ((const byte *) &ent->v, progs->entityfields * 4, 2166136261u), PR_GetString (ent->v.classname));
			for (f = 0; f < progs->entityfields; f++)
				fprintf (zt_file, "    f%d %08x\n", f, ((unsigned int *) &ent->v)[f]);
		}
	}
	fprintf (zt_file, "%d %08x %d\n", zt_frames - zt_left, h, active);
	if (--zt_left <= 0)
	{
		fclose (zt_file);
		zt_file = NULL;
		ZT_Free ();
		Con_Printf ("z_svtrace: %d frames written to traces/%s.txt\n", zt_frames, zt_name);
	}
}

static void ZT_Start_f (void)
{
	char path[MAX_OSPATH];

	if (Cmd_Argc () < 3)
	{
		Con_Printf ("z_svtrace <name> <frames>\n");
		return;
	}
	if (zt_script)
	{
		Con_Printf ("z_svtrace: not while z_script plays\n");
		return;
	}
	if (!sv.active || !sv.name[0])
	{
		Con_Printf ("z_svtrace: start a map first\n");
		return;
	}
	if (zt_file)
		fclose (zt_file);
	q_strlcpy (zt_name, Cmd_Argv (1), sizeof (zt_name));
	q_snprintf (path, sizeof (path), "%s/traces", com_gamedir);
	Sys_mkdir (path);
	q_snprintf (path, sizeof (path), "%s/traces/%s.txt", com_gamedir, zt_name);
	zt_file = fopen (path, "w");
	if (!zt_file)
	{
		Con_Printf ("z_svtrace: can't write %s\n", path);
		return;
	}
	zt_frames = zt_left = CLAMP (1, atoi (Cmd_Argv (2)), 1000000);
	ZT_Fixed ();
	/* restart the current map so every run starts from the same state */
	Cbuf_InsertText (va ("map %s\n", sv.name));
	Con_Printf ("z_svtrace: recording %d server frames of %s\n", zt_frames, sv.name);
}

static void ZT_Compare_f (void)
{
	char	pa[MAX_OSPATH], pb[MAX_OSPATH], la[128], lb[128];
	FILE	*a, *b;
	int	line = 0;

	if (Cmd_Argc () < 3)
	{
		Con_Printf ("z_svtrace_compare <a> <b>\n");
		return;
	}
	q_snprintf (pa, sizeof (pa), "%s/traces/%s.txt", com_gamedir, Cmd_Argv (1));
	q_snprintf (pb, sizeof (pb), "%s/traces/%s.txt", com_gamedir, Cmd_Argv (2));
	a = fopen (pa, "r");
	b = fopen (pb, "r");
	if (!a || !b)
	{
		Con_Printf ("z_svtrace_compare: missing trace\n");
		if (a) fclose (a);
		if (b) fclose (b);
		return;
	}
	for (;;)
	{
		char *ra = fgets (la, sizeof (la), a), *rb = fgets (lb, sizeof (lb), b);
		if (!ra && !rb)
		{
			Con_Printf ("z_svtrace_compare: identical (%d frames)\n", line);
			break;
		}
		if (!ra || !rb || strcmp (la, lb))
		{
			Con_Printf ("z_svtrace_compare: first difference at frame %d\n  %s  %s", line, ra ? la : "(end)\n", rb ? lb : "(end)\n");
			break;
		}
		line++;
	}
	fclose (a);
	fclose (b);
}

void Zero_SvTraceInit (void)
{
	Cmd_AddCommand ("z_svtrace", ZT_Start_f);
	Cmd_AddCommand ("z_script", ZT_Script_f);
	Cvar_RegisterVariable (&zt_detail);
	Cmd_AddCommand ("z_svtrace_compare", ZT_Compare_f);
}
