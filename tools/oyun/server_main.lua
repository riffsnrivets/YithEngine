-- Test wrapper around the example's scripts/server/main.lua (copied to oyun.lua by kapi.py):
-- prints a DURUM line whenever the player's state changes. It never writes to the game.
local game = require("oyun")
local weapons, soldier = require("weapons"), require("soldier")
local last, map
local tick, start, load = game.tick, game.map_start, game.load

local function state()
  local p = engine.players()[1]
  local e = p and engine.get(p)
  local w = p and weapons.players[p]
  if not e or not w then return end
  local owned = {}
  for slot = 1, 9 do if w.owned[slot] then owned[#owned + 1] = slot end end
  local gun = w.ammo[2]
  return ("DURUM can=%d zirh=%d silah=%d sahip=%s sarjor=%d yedek=%d asker=%d"):format(
    e.health, e.armor, w.selected, table.concat(owned, "+"), gun.clip, gun.reserve, soldier.alive())
end

function game.map_start(name)
  start(name)
  print("OLAY harita " .. name)
end

function game.load(data)
  load(data)
  last = nil
  print("OLAY yuklendi")
end

function game.tick(time, dt)
  if tick then tick(time, dt) end
  local now = state()
  if now and now ~= last then
    last = now
    print(now)
    if now:find("can=[-0]") then print(("OLAY oldu, saniye %.1f"):format(time)) end
  end
end

return game
