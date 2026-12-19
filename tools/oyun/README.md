# The example game's eight points

`kapi` plays `sdk/example_lua` (with LibreQuake, no id data) from the menu to its end screen and checks:
new game, weapon 1 kills, weapon 2 is picked up and selected, health pickup on the HUD, restart after death,
level 2 with the inventory kept, save + quit + load gives the same state, end screen.

- `kosu1.txt`, `kosu2.txt`: the two runs, played by `z_script` (`Quake/zero_svtrace.c`): fixed frame time and
  seeded randomness, so they play the same every time. `echo ADIM x` closes a part that `kapi.py` looks at.
- `server_main.lua`, `client_main.lua`: wrap the example's `main.lua` files and print the player's state and the
  HUD text when they change. They never write to the game.
- Logs of the last run: `.kapi/oyun_kosu1.log`, `.kapi/oyun_kosu2.log`.

If the levels, the soldier or the weapons change, the timings in the two files may need to follow: read the logs.
