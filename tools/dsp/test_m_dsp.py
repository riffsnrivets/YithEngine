#!/usr/bin/env python3
"""
Compile and benchmark verification script for Task M (GoldSrc-style Room Audio DSP).
Uses `zig cc` to compile Quake/snd_zero_dsp.c, Quake/snd_dma.c, and Quake/snd_mix.c
with -Wall -Wextra, and runs a standalone C unit test & CPU benchmark harness
without running any engine executable.
"""

import os
import subprocess
import sys
import tempfile

ROOT_DIR = os.path.dirname(os.path.abspath(__file__))
QUAKE_DIR = os.path.join(ROOT_DIR, "zero_src", "Quake")
SDL2_INC = os.path.join(ROOT_DIR, "zero_src", "Windows", "SDL2", "include")

HARNESS_C = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
#include <windows.h>

#include "quakedef.h"
#undef main

/* Directly include snd_zero_dsp.c to access static state & internals for testing */
#include "snd_zero_dsp.c"

/* Minimal mock globals required by Quake headers */
client_static_t cls;
client_state_t  cl;
volatile dma_t *shm = NULL;
dma_t           mock_shm;
double          realtime = 0.0;
double          host_frametime = 0.016;
vec3_t          vec3_origin = {0.0f, 0.0f, 0.0f};

static char last_con_msg[2048];
static int  con_msg_count = 0;

void Con_Printf (const char *fmt, ...)
{
    va_list argptr;
    va_start (argptr, fmt);
    vsnprintf (last_con_msg, sizeof(last_con_msg), fmt, argptr);
    va_end (argptr);
    con_msg_count++;
    printf ("  [Con_Printf] %s", last_con_msg);
}

void Cvar_RegisterVariable (cvar_t *variable)
{
    variable->value = (float) atof (variable->string);
}

void Cmd_AddCommand (const char *cmd_name, xcommand_t function)
{
    (void)cmd_name;
    (void)function;
}

vec_t VectorLength (vec3_t v)
{
    return sqrtf (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

static LARGE_INTEGER qpc_freq;
static int qpc_init = 0;

double Sys_DoubleTime (void)
{
    LARGE_INTEGER now;
    if (!qpc_init)
    {
        QueryPerformanceFrequency (&qpc_freq);
        qpc_init = 1;
    }
    QueryPerformanceCounter (&now);
    return (double)now.QuadPart / (double)qpc_freq.QuadPart;
}

/* Mock environment geometry for raycast & leaf tests */
static float mock_room_half_x = 120.0f;
static float mock_room_half_y = 120.0f;
static float mock_room_ceil_z = 110.0f;
static float mock_room_floor_z = 64.0f;
static int   mock_sky_ceiling = 0;
static int   mock_leaf_contents = CONTENTS_EMPTY;
static mleaf_t mock_leaf;

mleaf_t *Mod_PointInLeaf (vec3_t p, qmodel_t *model)
{
    if (!model)
        return NULL;
    if (mock_sky_ceiling && p[2] >= mock_room_ceil_z - 1.0f)
        mock_leaf.contents = CONTENTS_SKY;
    else
        mock_leaf.contents = mock_leaf_contents;
    return &mock_leaf;
}

/* Simulate axis-aligned room box intersection for SV_RecursiveHullCheck */
qboolean SV_RecursiveHullCheck (hull_t *hull, int num, float p1f, float p2f, vec3_t p1, vec3_t p2, trace_t *trace)
{
    float dx = p2[0] - p1[0];
    float dy = p2[1] - p1[1];
    float dz = p2[2] - p1[2];
    float tmin = 1.0f;

    (void)hull;
    (void)num;
    (void)p1f;
    (void)p2f;

    if (fabsf(dx) > 1e-5f)
    {
        float tx = ((dx > 0.0f ? mock_room_half_x : -mock_room_half_x) - p1[0]) / dx;
        if (tx >= 0.0f && tx < tmin) tmin = tx;
    }
    if (fabsf(dy) > 1e-5f)
    {
        float ty = ((dy > 0.0f ? mock_room_half_y : -mock_room_half_y) - p1[1]) / dy;
        if (ty >= 0.0f && ty < tmin) tmin = ty;
    }
    if (fabsf(dz) > 1e-5f)
    {
        float tz = ((dz > 0.0f ? mock_room_ceil_z : -mock_room_floor_z) - p1[2]) / dz;
        if (tz >= 0.0f && tz < tmin) tmin = tz;
    }

    if (tmin < 1.0f)
    {
        trace->fraction = tmin;
        trace->endpos[0] = p1[0] + dx * tmin;
        trace->endpos[1] = p1[1] + dy * tmin;
        trace->endpos[2] = p1[2] + dz * tmin;
        return false;
    }

    trace->fraction = 1.0f;
    VectorCopy (p2, trace->endpos);
    return true;
}

static void set_cvar (cvar_t *v, float val)
{
    v->value = val;
}

int main (void)
{
    int failures = 0;
    qmodel_t dummy_world;
    vec3_t origin = {0.0f, 0.0f, 0.0f};
    int i, pass;

    memset (&dummy_world, 0, sizeof(dummy_world));
    memset (&mock_shm, 0, sizeof(mock_shm));
    mock_shm.speed = 44100;
    mock_shm.samplebits = 16;
    mock_shm.channels = 2;
    shm = &mock_shm;

    cls.state = ca_connected;
    cl.worldmodel = &dummy_world;

    printf ("=== Task M: Zero Engine Room Audio DSP Verification & Benchmark ===\n");
    S_ZeroDSP_Init ();
    set_cvar (&z_dsp, 2.0f);
    set_cvar (&z_dsp_debug, 1.0f);

    /* 1. Test Small Room Preset */
    mock_room_half_x = 128.0f;
    mock_room_half_y = 128.0f;
    mock_room_ceil_z = 112.0f;
    mock_sky_ceiling = 0;
    mock_leaf_contents = CONTENTS_EMPTY;
    realtime = 1.0;
    S_ZeroDSP_UpdateEnv (origin, 0.016);
    if (zdsp.current_preset != ZDSP_PRESET_SMALL_ROOM || zdsp.underwater != false)
    {
        printf ("FAIL: Expected SMALL_ROOM (0), got %d (uw=%d)\n", zdsp.current_preset, zdsp.underwater);
        failures++;
    }
    else
    {
        printf ("PASS [1]: Small room detected -> %s (%s)\n",
                zdsp_presets[zdsp.current_preset].id_name,
                zdsp_presets[zdsp.current_preset].tr_name);
    }

    /* 2. Test Corridor Preset (narrow X, long Y) */
    mock_room_half_x = 64.0f;
    mock_room_half_y = 600.0f;
    mock_room_ceil_z = 128.0f;
    mock_sky_ceiling = 0;
    realtime = 2.0;
    S_ZeroDSP_UpdateEnv (origin, 0.016);
    if (zdsp.current_preset != ZDSP_PRESET_CORRIDOR)
    {
        printf ("FAIL: Expected CORRIDOR (1), got %d\n", zdsp.current_preset);
        failures++;
    }
    else
    {
        printf ("PASS [2]: Corridor detected -> %s (%s)\n",
                zdsp_presets[zdsp.current_preset].id_name,
                zdsp_presets[zdsp.current_preset].tr_name);
    }

    /* 3. Test Large Hall Preset */
    mock_room_half_x = 650.0f;
    mock_room_half_y = 650.0f;
    mock_room_ceil_z = 480.0f;
    mock_sky_ceiling = 0;
    realtime = 3.0;
    S_ZeroDSP_UpdateEnv (origin, 0.016);
    if (zdsp.current_preset != ZDSP_PRESET_LARGE_HALL)
    {
        printf ("FAIL: Expected LARGE_HALL (2), got %d\n", zdsp.current_preset);
        failures++;
    }
    else
    {
        printf ("PASS [3]: Large hall detected -> %s (%s)\n",
                zdsp_presets[zdsp.current_preset].id_name,
                zdsp_presets[zdsp.current_preset].tr_name);
    }

    /* Verify smooth transition between presets (cur_wet should interpolate smoothly) */
    {
        float wet_start = zdsp.cur_wet;
        float wet_target = zdsp_presets[ZDSP_PRESET_LARGE_HALL].wet;
        for (i = 0; i < 20; i++)
            S_ZeroDSP_UpdateEnv (origin, 0.016);
        float wet_mid = zdsp.cur_wet;
        for (i = 0; i < 120; i++)
            S_ZeroDSP_UpdateEnv (origin, 0.016);
        float wet_end = zdsp.cur_wet;
        if (!(wet_mid > wet_start && wet_end > wet_mid && fabsf(wet_end - wet_target) < 0.005f))
        {
            printf ("FAIL: Smooth preset transition check failed (start=%.3f mid=%.3f end=%.3f target=%.3f)\n",
                    wet_start, wet_mid, wet_end, wet_target);
            failures++;
        }
        else
        {
            printf ("PASS [4]: Smooth preset parameter interpolation verified (wet: %.3f -> %.3f -> %.3f)\n",
                    wet_start, wet_mid, wet_end);
        }
    }

    /* 4. Test Outdoors Preset (sky ceiling) */
    mock_room_half_x = 900.0f;
    mock_room_half_y = 900.0f;
    mock_room_ceil_z = 600.0f;
    mock_sky_ceiling = 1;
    realtime = 5.0;
    S_ZeroDSP_UpdateEnv (origin, 0.016);
    if (zdsp.current_preset != ZDSP_PRESET_OUTDOORS)
    {
        printf ("FAIL: Expected OUTDOORS (3), got %d\n", zdsp.current_preset);
        failures++;
    }
    else
    {
        printf ("PASS [5]: Outdoors detected -> %s (%s)\n",
                zdsp_presets[zdsp.current_preset].id_name,
                zdsp_presets[zdsp.current_preset].tr_name);
    }

    /* 5. Test Reverb Tail Generation in Large Hall */
    mock_sky_ceiling = 0;
    mock_room_half_x = 650.0f;
    mock_room_half_y = 650.0f;
    mock_room_ceil_z = 480.0f;
    realtime = 6.0;
    S_ZeroDSP_Reset ();
    S_ZeroDSP_UpdateEnv (origin, 0.016);
    for (i = 0; i < 120; i++)
        S_ZeroDSP_UpdateEnv (origin, 0.016);

    {
        portable_samplepair_t buf[4096];
        double tail_energy = 0.0;
        memset (buf, 0, sizeof(buf));
        /* Feed a short 32-sample burst at t=0 */
        for (i = 0; i < 32; i++)
        {
            buf[i].left  = 4000 * 256;
            buf[i].right = 4000 * 256;
        }
        S_ZeroDSP_Process (buf, 4096);
        for (i = 1500; i < 4096; i++)
        {
            double l = (double)buf[i].left / 256.0;
            double r = (double)buf[i].right / 256.0;
            tail_energy += l * l + r * r;
        }
        if (tail_energy <= 1e5)
        {
            printf ("FAIL: Expected non-zero reverb tail energy, got %.2f\n", tail_energy);
            failures++;
        }
        else
        {
            printf ("PASS [6]: Single-pass comb + allpass reverb tail verified (tail_energy=%.2e)\n", tail_energy);
        }
    }

    /* 6. Test Underwater Low-Pass Filter Attenuation (200 Hz vs 5000 Hz) */
    mock_leaf_contents = CONTENTS_WATER;
    realtime = 8.0;
    S_ZeroDSP_Reset ();
    set_cvar (&z_dsp, 2.0f);
    for (i = 0; i < 150; i++)
    {
        realtime += 0.25;
        S_ZeroDSP_UpdateEnv (origin, 0.05);
    }
    /* Isolate underwater LPF by zeroing wet reverb temporarily */
    zdsp.cur_wet = 0.0f;
    zdsp.cur_dry = 1.0f;
    zdsp.cur_uw_mix = 1.0f;
    {
        portable_samplepair_t low_buf[2048], high_buf[2048];
        double low_rms = 0.0, high_rms = 0.0;
        for (i = 0; i < 2048; i++)
        {
            int s_low  = (int)(sin(2.0 * M_PI * 200.0  * i / 44100.0) * 8000.0 * 256.0);
            int s_high = (int)(sin(2.0 * M_PI * 5000.0 * i / 44100.0) * 8000.0 * 256.0);
            low_buf[i].left = low_buf[i].right = s_low;
            high_buf[i].left = high_buf[i].right = s_high;
        }
        memset (zdsp.uw_lp1, 0, sizeof(zdsp.uw_lp1));
        memset (zdsp.uw_lp2, 0, sizeof(zdsp.uw_lp2));
        S_ZeroDSP_Process (low_buf, 2048);

        memset (zdsp.uw_lp1, 0, sizeof(zdsp.uw_lp1));
        memset (zdsp.uw_lp2, 0, sizeof(zdsp.uw_lp2));
        S_ZeroDSP_Process (high_buf, 2048);

        for (i = 512; i < 2048; i++)
        {
            double l = (double)low_buf[i].left / 256.0;
            double h = (double)high_buf[i].left / 256.0;
            low_rms  += l * l;
            high_rms += h * h;
        }
        low_rms  = sqrt (low_rms / 1536.0);
        high_rms = sqrt (high_rms / 1536.0);
        if (!(low_rms > high_rms * 8.0))
        {
            printf ("FAIL: Underwater LPF attenuation insufficient (200Hz RMS=%.1f, 5kHz RMS=%.1f)\n",
                    low_rms, high_rms);
            failures++;
        }
        else
        {
            printf ("PASS [7]: Underwater low-pass filter verified (200 Hz RMS=%.1f vs 5000 Hz RMS=%.1f, ratio=%.1fx)\n",
                    low_rms, high_rms, low_rms / (high_rms + 1e-6));
        }
    }

    /* 7. Benchmark CPU Cost of Single-Pass Mixer across z_dsp = 0, 1, 2 */
    printf ("\n=== Single-Pass Mixer CPU Benchmark (1024 stereo samples @ 44.1 kHz = 23.22 ms audio/pass) ===\n");
    {
        portable_samplepair_t bench_buf[1024];
        int tiers[3] = {0, 1, 2};
        int t_idx;
        const int NUM_PASSES = 2000;

        for (t_idx = 0; t_idx < 3; t_idx++)
        {
            int tier = tiers[t_idx];
            double t0, t1, total_ms, per_pass_ms, us_per_1k, budget_pct;

            S_ZeroDSP_Reset ();
            set_cvar (&z_dsp, (float)tier);
            zdsp.cur_wet = 0.26f;
            zdsp.cur_feedback = 0.78f;
            zdsp.cur_damping = 0.28f;
            zdsp.cur_ap_gain = 0.50f;
            zdsp.cur_uw_mix = (tier == 2) ? 0.5f : 0.0f;

            for (i = 0; i < 1024; i++)
            {
                bench_buf[i].left  = (int)(sin(i * 0.1) * 4000 * 256);
                bench_buf[i].right = (int)(cos(i * 0.1) * 4000 * 256);
            }

            /* Warmup */
            for (pass = 0; pass < 50; pass++)
                S_ZeroDSP_Process (bench_buf, 1024);

            t0 = Sys_DoubleTime ();
            for (pass = 0; pass < NUM_PASSES; pass++)
                S_ZeroDSP_Process (bench_buf, 1024);
            t1 = Sys_DoubleTime ();

            total_ms    = (t1 - t0) * 1000.0;
            per_pass_ms = total_ms / (double)NUM_PASSES;
            us_per_1k   = per_pass_ms * 1000.0;
            budget_pct  = (per_pass_ms / (1024.0 * 1000.0 / 44100.0)) * 100.0;

            printf ("  z_dsp %d: %.4f ms / pass (%.2f us / 1024 samples) | %.3f%% of 44.1 kHz audio budget\n",
                    tier, per_pass_ms, us_per_1k, budget_pct);
        }
    }

    printf ("\n=== S_ZeroDSP_PrintInfo Output ===\n");
    S_ZeroDSP_PrintInfo ();

    if (failures > 0)
    {
        printf ("\nFAILED with %d error(s)!\n", failures);
        return 1;
    }
    printf ("\nALL TESTS PASSED (0 errors).\n");
    return 0;
}
"""


def run_cmd(cmd, cwd=None):
    res = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if res.returncode != 0:
        print("COMMAND FAILED:", " ".join(cmd))
        print("STDOUT:\n", res.stdout)
        print("STDERR:\n", res.stderr)
        sys.exit(res.returncode)
    return res


def main():
    zig_cc = [sys.executable, "-m", "ziglang", "cc"]
    cflags = [
        "-std=gnu11",
        "-O2",
        "-Wall",
        "-Wextra",
        "-Wno-unused-parameter",
        "-Wno-sign-compare",
        "-Wno-missing-field-initializers",
        f"-I{QUAKE_DIR}",
        f"-I{SDL2_INC}",
        "-DUSE_CODEC_WAV",
    ]

    with tempfile.TemporaryDirectory() as tmpdir:
        # 1. Syntax & warning check on snd_zero_dsp.c, snd_dma.c, snd_mix.c
        for src_name in ("snd_zero_dsp.c", "snd_dma.c", "snd_mix.c"):
            src_path = os.path.join(QUAKE_DIR, src_name)
            obj_path = os.path.join(tmpdir, src_name + ".o")
            print(f"[Compile Check] {src_name} ...")
            res = run_cmd(zig_cc + cflags + ["-c", src_path, "-o", obj_path])
            if res.stderr.strip():
                print(f"Warnings for {src_name}:\n{res.stderr}")
            else:
                print(f"  OK (0 warnings, 0 errors)")

        # 2. Build and run standalone DSP test & benchmark harness
        harness_src = os.path.join(tmpdir, "harness.c")
        harness_exe = os.path.join(tmpdir, "harness.exe")
        with open(harness_src, "w", encoding="utf-8") as f:
            f.write(HARNESS_C)

        print("\n[Building Standalone DSP Test & Benchmark Harness] ...")
        run_cmd(zig_cc + cflags + [harness_src, "-o", harness_exe])

        print("[Running DSP Test & Benchmark Harness] ...\n")
        res = run_cmd([harness_exe])
        print(res.stdout)


if __name__ == "__main__":
    main()
