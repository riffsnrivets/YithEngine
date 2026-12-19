/* Yith Engine -- start-up picture and the -version text (GPL v2 or later, see zero_quality.c)

The picture (zero_splash_png.h, drawn by tools/kimlik/ciz.py) is in the exe, so it is there with any game data.
It is drawn as soon as the renderer runs, stays while the rest loads, and goes after two seconds in all or at a key.
-nosplash: without it (the behaviour traces of the gate). */

#include "quakedef.h"
#include "zero.h"
#include "lodepng.h"
#ifdef _WIN32
#include <windows.h>
#endif

#define SPLASH_SECONDS	2.0

static const byte splash_png[] =
{
#include "zero_splash_png.h"
};

static gltexture_t	*splash;
static byte		*splash_pixels;
static double		splash_start;

/* The copyright lines the GPL asks to keep: here and in THIRD_PARTY.md, not on the screen of the game. */
void Zero_PrintVersion (void)
{
#ifdef _WIN32
	/* a windowed program has no output of its own: use the console it was typed in, unless output goes to a file */
	if (GetFileType (GetStdHandle (STD_OUTPUT_HANDLE)) == FILE_TYPE_UNKNOWN && AttachConsole ((DWORD) -1))
		freopen ("CONOUT$", "w", stdout);
#endif
	printf ("\n" ZERO_ENGINE_NAME " " ZERO_ENGINE_VERSION " (" __DATE__ ")\n"
		"based on QuakeSpasm " QUAKESPASM_VER_STRING "\n\n"
		"Copyright (C) 1996-2001 Id Software, Inc.\n"
		"Copyright (C) 2002-2009 John Fitzgibbons and others\n"
		"Copyright (C) 2007-2008 Kristian Duske\n"
		"Copyright (C) 2010-2019 QuakeSpasm developers\n"
		"Copyright (C) 2026 Yith Engine contributors\n\n"
		"This program is free software under the GNU General Public License, version 2 or\n"
		"later, and comes with ABSOLUTELY NO WARRANTY. See LICENSE and THIRD_PARTY.md.\n");
	fflush (stdout);
}

static void Zero_SplashDraw (void)
{
	float	old[4], s, w, h, x, y;

	GL_BeginRendering (&glx, &gly, &glwidth, &glheight);
	GL_Set2D ();

	glGetFloatv (GL_COLOR_CLEAR_VALUE, old);
	glClearColor (splash_pixels[0] / 255.0f, splash_pixels[1] / 255.0f, splash_pixels[2] / 255.0f, 1);
	glClear (GL_COLOR_BUFFER_BIT);
	glClearColor (old[0], old[1], old[2], old[3]);

	s = q_min ((float) glwidth / splash->width, (float) glheight / splash->height);
	w = splash->width * s;
	h = splash->height * s;
	x = (glwidth - w) / 2;
	y = (glheight - h) / 2;
	GL_Bind (splash);
	glBegin (GL_QUADS);
	glTexCoord2f (0, 0);
	glVertex2f (x, y);
	glTexCoord2f (1, 0);
	glVertex2f (x + w, y);
	glTexCoord2f (1, 1);
	glVertex2f (x + w, y + h);
	glTexCoord2f (0, 1);
	glVertex2f (x, y + h);
	glEnd ();

	GL_EndRendering ();
}

void Zero_SplashBegin (void)
{
	unsigned	w, h;

	if (COM_CheckParm ("-nosplash") || lodepng_decode32 (&splash_pixels, &w, &h, splash_png, sizeof (splash_png)))
		return;
	splash = TexMgr_LoadImage (NULL, "zero_splash", w, h, SRC_RGBA, splash_pixels, "", (src_offset_t) splash_pixels,
				   TEXPREF_LINEAR | TEXPREF_NOPICMIP);
	splash_start = Sys_DoubleTime ();
	scr_disabled_for_loading = true;	/* console lines printed meanwhile do not draw over it */
	Zero_SplashDraw ();
}

void Zero_SplashEnd (void)
{
	int	key, ch;

	if (!splash)
		return;

	Key_BeginInputGrab ();
	do
	{
		Zero_SplashDraw ();
		Sys_SendKeyEvents ();
		Key_GetGrabbedInput (&key, &ch);
		Sys_Sleep (16);
	} while (key == -1 && ch == -1 && Sys_DoubleTime () - splash_start < SPLASH_SECONDS);
	Key_EndInputGrab ();

	scr_disabled_for_loading = false;
	TexMgr_FreeTexture (splash);
	splash = NULL;
	free (splash_pixels);	/* lodepng (image.c) uses malloc */
	splash_pixels = NULL;
}
