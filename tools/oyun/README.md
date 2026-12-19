# The example game's eight points

`kapi` plays `sdk/example_lua` (with LibreQuake, no id data) from the menu to its end screen and checks:
new game, weapon 1 kills, weapon 2 is picked up and selected, health pickup on the HUD, restart after death,
level 1 played to its exit, level 2 with the inventory kept, save + quit + load gives the same state, level 2
played to its exit, end screen.

- `kosu1.txt`, `kosu2.txt`: the two runs, played by `z_script` (`Quake/zero_svtrace.c`): fixed frame time and
  seeded randomness, so they play the same every time. Menus, the first room, death and the axe
  are real keys. `echo ADIM x` closes a part that `kapi.py` looks at.
- `bot.lua`: plays the rest of both levels: it knows the way, turns to what it can see and fires. It sets the
  player's view and velocity; doors, switches, triggers, enemies and pickups are the game's own. If it does not
  get on for 20 seconds it prints `OLAY takildi` with its place; `OLAY yol bitti` means it stands at the open exit.
- `server_main.lua`, `client_main.lua`: wrap the example's `main.lua` files and print the player's state and the
  HUD text when they change. They change no rule, enemy or item.
- Logs of the last run: `.kapi/oyun_kosu1.log`, `.kapi/oyun_kosu2.log`.

If the levels, the soldier or the weapons change, the timings in the two files and the way in `bot.lua` may need to follow: read the logs.
