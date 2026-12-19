# Behaviour traces (SDK steps 1-2)

`kapi` (repository root, see `tools/kapi.py`) records the traces in throw-away game folders and compares
them with `baseline_e1m1_combat_linux.txt`, `baseline_e1m2_linux.txt` and `baseline_zero_test1.txt`. By hand:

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

## Our own map (zero_test1)

`trace_zero_test1.cfg` uses no id data: LibreQuake 0.09 as `id1`, `sdk/example_lua` as the game (Lua soldiers,
weapons, tokens) plus the soldier and weapon models. 2000 frames: token, pistol fight in the gallery, axe,
player death, respawn, door, lift, armour, way back. Things to know before changing it:

- `coop 1`: in single player the respawn is a `restart` command, which would wait behind the rest of the
  script and never run. With coop the player respawns in place.
- Walking speeds are set in the script: the defaults of id's and LibreQuake's `default.cfg` differ.
- A change in `sdk/example_lua` or in the map changes this trace too. If the change is intended, run `kapi`,
  check the rest is green, and copy `.kapi/ozgur/iz_zero_test1/traces/baseline_zero_test1.txt` over the old one
  in the same commit.

## 32-bit Windows baselines

`baseline_*_win32_x87.txt` and `baseline_*_win32_sse2.txt` are for the 32-bit builds (Makefile.w32 with
`CPUFLAGS='-march=pentium2 -mfpmath=387'` and `CPUFLAGS='-march=pentium4 -msse2 -mfpmath=sse'`). A 32-bit trace
cannot be compared with the 64-bit baselines: the per-frame hash differs from frame 0, and the two 32-bit
variants part ways where x87 and SSE rounding differ. Compare each build with its own baseline.
