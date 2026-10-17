# zero_phys tests

    cc -std=c99 -O2 -Wall -Wextra -D_POSIX_C_SOURCE=200809L -I../../Quake test_zero_phys.c ../../Quake/zero_phys.c -lm && ./a.out

1 falling box rests and sleeps · 2 five-box stack stands and sleeps · 3 sphere rolls
(spin = speed / radius) · 4 10-capsule chain: no energy gain · 5 15-part ragdoll:
cone limits within 8 deg, lands, sleeps · 6 determinism hash + cost for 64 bodies / 56 joints.

Design notes (things that were measured, not guessed):
- friction is applied after all normal pushes of a substep, from the slip of each
  contact point; inline friction made stacks walk and explode
- a velocity pass takes back separation the projection created and stops resting-slow
  approach (restitution 0); impacts are left to the position solver
- box corners are rounded (inset + radius) so an aligned box rests on the face below,
  not on its edge
- odd substeps walk contact lists backwards: removes a sideways creep of tall stacks
- a second contact pass per substep made things worse (friction only sees the last pass)
