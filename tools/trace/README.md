# Behaviour traces (SDK steps 1-2)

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
