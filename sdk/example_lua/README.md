# example_lua: a small game as a starting point

Two levels, two weapons, two enemies, an end screen. Every rule is a Lua file you can read and change; the engine
is not touched. To start your own game from it, run `py -3 tools/yeni_oyun.py <name>` in the repository: it copies this
folder and the enemy models, and prints the command that starts it. Step by step, in Turkish: `sdk/ILK_OYUN.md`.

| File | What it does |
|---|---|
| `quake.rc` | start-up: first map (`z_startmap`), opens the menu |
| `scripts/server/main.lua` | connects the modules below to the engine's hooks; start reading here |
| `scripts/server/campaign.lua` | levels: locked exit, next map, what is carried along, end screen |
| `scripts/server/weapons.lua` | one state machine for all weapons: draw, fire, reload, switch |
| `scripts/server/weapons_axe.lua`, `weapons_pistol.lua` | one weapon each: numbers and what a shot does |
| `scripts/server/pickups.lua` | weapons, ammo and medkits on the floor |
| `scripts/server/robot.lua` | enemy: slow, one heavy shot with a warning. The shorter of the two to copy from |
| `scripts/server/soldier.lua` | enemy: patrols, chases, fires bursts, hit zones |
| `scripts/server/coins.lua` | tokens, only on maps without a `lua_exit` (`zero_test1`) |
| `scripts/client/main.lua` | HUD and end screen; only draws what the server sends |
| `maps/`, `models/`, `sound/`, `gfx/` | built maps, models, sounds, menu title and manual page; where they come from: `KAYNAK.md` in the folder |

The enemy models live in `tools/iqm` (`soldier/soldier.*`, `robot.*`) and belong into `models/`.

## Try a change

- Numbers: edit `damage` in `weapons_pistol.lua`, then type `z_lua_reload` in the console. No restart.
- A weapon: copy `weapons_pistol.lua`, give it a free `slot`, add a `register` line in `weapons.lua` and a pickup in `pickups.lua`.
- An enemy: copy `robot.lua`, change the class name in `install`, connect it in `main.lua` in the same places as `robot`,
  and count it in `enemies()` of `campaign.lua`.
- A level: put an `info_player_start`, some `monster_*_lua` and a `lua_exit` whose `target` is the next map. Doors,
  switches and triggers are the usual ones (`func_door`, `trigger_once`, ...). The two levels here are written by `tools/maps/oda/gen_oda.py`;
  TrenchBroom works as well (`tools/maps/trenchbroom`).

All functions and hooks: `sdk/LUA_API.md`.
