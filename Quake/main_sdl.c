/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2005 John Fitzgibbons and others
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
#if defined(SDL_FRAMEWORK) || defined(NO_SDL_CONFIG)
#if defined(USE_SDL2)
#include <SDL2/SDL.h>
#else
#include <SDL/SDL.h>
#endif
#else
#include "SDL.h"
#endif
#include <stdio.h>
#ifdef __EMSCRIPTEN__
#include <gl4esinit.h>
#endif

static void Sys_AtExit (void)
{
	SDL_Quit();
}

static void Sys_InitSDL (void)
{
#if defined(USE_SDL2)
	SDL_version v;
	SDL_version *sdl_version = &v;
	SDL_GetVersion(&v);
#else
	const SDL_version *sdl_version = SDL_Linked_Version();
#endif

	Sys_Printf("Found SDL version %i.%i.%i\n",sdl_version->major,sdl_version->minor,sdl_version->patch);

	if (SDL_Init(0) < 0) {
		Sys_Error("Couldn't init SDL: %s", SDL_GetError());
	}
	atexit(Sys_AtExit);
}

/* Zero: the hunk used to be a fixed 384 MB. Measured need is 12-14 MB (zero_test1, e1m2, Lua game),
   and a fixed 384 MB request cannot be satisfied on the low-end machines Zero targets.
   The default now follows the machine: a quarter of physical RAM, between 24 and 256 MB.
   -heapsize <KB> still overrides it. */
#define ZERO_MIN_MEMORY (24 * 1024 * 1024)
#define ZERO_MAX_MEMORY (256 * 1024 * 1024)

static int Zero_DefaultMemory (void)
{
#if defined(USE_SDL2)
	int ram_mb = SDL_GetSystemRAM ();	/* physical RAM in MB, 0 or less when unknown */
	if (ram_mb > 0)
	{
		int quarter_mb = ram_mb / 4;
		if (quarter_mb < ZERO_MIN_MEMORY / (1024 * 1024))
			return ZERO_MIN_MEMORY;
		if (quarter_mb > ZERO_MAX_MEMORY / (1024 * 1024))
			return ZERO_MAX_MEMORY;
		return quarter_mb * 1024 * 1024;
	}
#endif
	return 64 * 1024 * 1024;	/* RAM size unknown */
}

static quakeparms_t	parms;

#if defined(__MINGW32__) && !defined(_WIN64)
/* Zero: the runtime's own _matherr is built for Pentium 4 (SSE2 with no CPU check). Install ours, so a
   math error on an old CPU lands in code we compiled. Returning 0 keeps the default result and errno. */
#include <math.h>
extern void __cdecl __setusermatherr (int (__cdecl *) (struct _exception *));
static int __cdecl Zero_MathErr (struct _exception *e)
{
	(void) e;
	return 0;
}
#endif

// On OS X we call SDL_main from the launcher, but SDL2 doesn't redefine main
// as SDL_main on OS X anymore, so we do it ourselves.
#if defined(USE_SDL2) && defined(__APPLE__)
#define main SDL_main
#endif

#ifdef _WIN32
/* Zero: on hybrid laptops (Intel + NVIDIA/AMD) ask the driver for the discrete GPU */
#ifndef ZERO_IGPU_TEST	/* test build: leave the choice to the driver -> integrated GPU on most laptops */
__declspec(dllexport) unsigned long NvOptimusEnablement = 0x00000001;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
#endif

/* Zero: single instance guard. Launching a .bat from Explorer could start a second,
   argument-less copy that played the demo loop and locked the exe. A named mutex
   lets only the first copy run; -multi allows several (e.g. local multiplayer tests).
   (<windows.h> is already pulled in through the SDL headers on Windows.) */
static int Zero_AnotherInstanceRunning (void)
{
	if (COM_CheckParm ("-multi") || COM_CheckParm ("-dedicated"))
		return 0;
	return CreateMutexA (NULL, 0, "ZeroEngine_SingleInstance") != NULL
		&& GetLastError () == 183 /* ERROR_ALREADY_EXISTS */;
}
#endif

int main(int argc, char *argv[])
{
#ifdef __EMSCRIPTEN__
	initialize_gl4es();
#endif
	int		t;
	double		time, oldtime, newtime;

	host_parms = &parms;
	parms.basedir = ".";

	parms.argc = argc;
	parms.argv = argv;

	parms.errstate = 0;

	COM_InitArgv(parms.argc, parms.argv);

	if (COM_CheckParm ("-version"))
	{
		Zero_PrintVersion ();
		return 0;
	}

	isDedicated = (COM_CheckParm("-dedicated") != 0);

#if defined(__MINGW32__) && !defined(_WIN64)
	__setusermatherr (Zero_MathErr);
#endif

#ifdef _WIN32
	if (Zero_AnotherInstanceRunning ())
		return 0;	/* the running copy keeps its window and its files */
#endif

	Sys_InitSDL ();

	Sys_Init();

	Sys_Printf("Initializing " ZERO_ENGINE_NAME " " ZERO_ENGINE_VERSION "\n");

	parms.memsize = Zero_DefaultMemory ();
	if (COM_CheckParm("-heapsize"))
	{
		t = COM_CheckParm("-heapsize") + 1;
		if (t < com_argc)
			parms.memsize = Q_atoi(com_argv[t]) * 1024;
	}

	parms.membase = malloc (parms.memsize);

	if (!parms.membase)
		Sys_Error ("Not enough memory free; check disk space\n");

	Sys_Printf("Host_Init\n");
	Host_Init();

	oldtime = Sys_DoubleTime();
	if (isDedicated)
	{
		while (1)
		{
			newtime = Sys_DoubleTime ();
			time = newtime - oldtime;

			while (time < sys_ticrate.value )
			{
				SDL_Delay(1);
				newtime = Sys_DoubleTime ();
				time = newtime - oldtime;
			}

			Host_Frame (time);
			oldtime = newtime;
		}
	}
	else
	while (1)
	{
		/* If we have no input focus at all, sleep a bit (Zero: not while z_script plays a test) */
		if ((!VID_HasMouseOrInputFocus() && !Zero_ScriptOwnsKeys ()) || cl.paused)
		{
			SDL_Delay(16);
		}
		/* If we're minimised, sleep a bit more */
		if (VID_IsMinimized())
		{
			scr_skipupdate = 1;
			SDL_Delay(32);
		}
		else
		{
			scr_skipupdate = 0;
		}
		newtime = Sys_DoubleTime ();
		time = newtime - oldtime;

		Host_Frame (time);

		if (time < sys_throttle.value && !cls.timedemo)
			SDL_Delay(1);

		oldtime = newtime;
	}

	return 0;
}
