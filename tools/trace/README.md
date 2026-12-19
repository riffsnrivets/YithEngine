# Behaviour traces (SDK steps 1-2)

`kapi` (repository root, see `tools/kapi.py`) records both traces in a throw-away game folder and
compares them with the `baseline_*_linux.txt` files. By hand:

Record (Linux test harness, game dir qzero):

    ./zero -basedir . -game qzero -window +map e1m2 +exec trace_e1m2.cfg
    ./zero -basedir . -game qzero -window +map e1m1 +exec trace_e1m1_combat.cfg

then `z_svtrace_compare <a> <b>` (files in qzero/traces/).

While recording, the server runs at a fixed 50 Hz, QuakeC random() and the
monster chase-direction rolls (sv_move.c) use one seeded stream, and the world
waits until the player has spawned (connection time no longer leaks in).
`z_svtrace_detail N` dumps every entity and field for the first N frames.

0.4.7: the GameAPI 1.0 / QuakeC adapter build matches a build without the
adapter frame for frame on both scenarios (e1m1 combat: 1422 frames, incl.
rocket fire, player death and respawn).

## 32-bit Windows baselines

`baseline_*_win32_x87.txt` and `baseline_*_win32_sse2.txt` are for the 32-bit builds (Makefile.w32 with
`CPUFLAGS='-march=pentium2 -mfpmath=387'` and `CPUFLAGS='-march=pentium4 -msse2 -mfpmath=sse'`). A 32-bit trace
cannot be compared with the 64-bit baselines: the per-frame hash differs from frame 0, and the two 32-bit
variants part ways where x87 and SSE rounding differ. Compare each build with its own baseline.
