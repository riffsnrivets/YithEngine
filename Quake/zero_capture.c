/*
Copyright (C) 2026 Zero Engine contributors

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.
*/
// Zero: z_capture -- records rendered frames as a PNG sequence for frame-by-frame inspection
// (view models, animations, effects), like a video that can be stepped through.
//
//   z_capture <name> <frames> [step]   saves every step-th frame to <game>/capture/<name>_NNNN.png
//   z_capture stop                     ends early
//
// While recording, game time advances by exactly z_capture_dt per rendered frame (host_framerate),
// so slow PNG writes do not skip animation frames and two recordings of the same script line up.

#include "quakedef.h"
#include "q_ctype.h"
#include "zero.h"

cvar_t	z_capture_dt = {"z_capture_dt", "0.0166667", CVAR_NONE};	// game seconds per frame (60 fps)

static char	zc_name[32];
static int	zc_left;		// frames still to render
static int	zc_step;
static int	zc_frame;		// rendered frames since start
static int	zc_written;
static char	zc_saved_framerate[32];

static void Zero_Capture_Stop (void)
{
	if (!zc_left)
		return;
	zc_left = 0;
	Cvar_Set ("host_framerate", zc_saved_framerate);
	Con_Printf ("z_capture: %d frames written to %s/capture/%s_*.png\n", zc_written, com_gamedir, zc_name);
}

static void Zero_Capture_f (void)
{
	const char *name;
	int i;

	if (Cmd_Argc () == 2 && !q_strcasecmp (Cmd_Argv (1), "stop"))
	{
		Zero_Capture_Stop ();
		return;
	}
	if (Cmd_Argc () < 3)
	{
		Con_Printf ("usage: z_capture <name> <frames> [step]  |  z_capture stop\n");
		return;
	}
	name = Cmd_Argv (1);
	for (i = 0; name[i]; i++)
		if (!(q_isalnum (name[i]) || name[i] == '_' || name[i] == '-') || i >= (int) sizeof (zc_name) - 1)
		{
			Con_Printf ("z_capture: name may only contain letters, digits, _ and - (max %d)\n", (int) sizeof (zc_name) - 1);
			return;
		}
	Zero_Capture_Stop ();
	q_strlcpy (zc_name, name, sizeof (zc_name));
	zc_left = Q_atoi (Cmd_Argv (2));
	zc_step = (Cmd_Argc () > 3) ? Q_atoi (Cmd_Argv (3)) : 1;
	if (zc_left <= 0 || zc_left > 100000 || zc_step <= 0)
	{
		zc_left = 0;
		Con_Printf ("z_capture: frames must be 1..100000, step >= 1\n");
		return;
	}
	zc_frame = zc_written = 0;
	q_strlcpy (zc_saved_framerate, host_framerate.string, sizeof (zc_saved_framerate));
	Cvar_SetValue ("host_framerate", z_capture_dt.value > 0 ? z_capture_dt.value : 1.0f / 60.0f);
	Sys_mkdir (va ("%s/capture", com_gamedir));
	Con_DPrintf ("z_capture: recording %d frames (every %d) as %s\n", zc_left, zc_step, zc_name);	// not into the frames
}

/* called once per rendered frame, after everything is drawn and before the buffers swap */
void Zero_CaptureFrame (void)
{
	byte *buffer;

	if (!zc_left)
		return;
	if (zc_frame++ % zc_step == 0)
	{
		buffer = (byte *) malloc (glwidth * glheight * 3);
		if (buffer)
		{
			glPixelStorei (GL_PACK_ALIGNMENT, 1);
			glReadPixels (glx, gly, glwidth, glheight, GL_RGB, GL_UNSIGNED_BYTE, buffer);
			if (Image_WritePNG (va ("capture/%s_%04d.png", zc_name, zc_written), buffer, glwidth, glheight, 24, false))
				zc_written++;
			free (buffer);
		}
	}
	if (--zc_left == 0)
	{
		zc_left = 1;	// let Stop restore host_framerate and report
		Zero_Capture_Stop ();
	}
}

void Zero_CaptureInit (void)
{
	Cvar_RegisterVariable (&z_capture_dt);
	Cmd_AddCommand ("z_capture", Zero_Capture_f);
}
