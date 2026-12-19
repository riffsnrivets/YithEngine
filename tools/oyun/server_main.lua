-- Test wrapper around the example's scripts/server/main.lua (copied to oyun.lua by kapi.py):
-- prints a DURUM line whenever the player's state changes, and lets bot.lua play when it is told to.
-- It never changes a rule, an enemy or an item.
local game = require("oyun")
local weapons, campaign, bot = require("weapons"), require("campaign"), require("bot")
local last, map
local tick, start, load, input = game.tick, game.map_start, game.load, game.player_input
local save = game.save

local function state()
  local p = engine.players()[1]
  local e = p and engine.get(p)
  local w = p and weapons.players[p]
  if not e or not w then return end
  local owned = {}
  for slot = 1, 9 do if w.owned[slot] then owned[#owned + 1] = slot end end
  local gun = w.ammo[2]
  return ("DURUM can=%d zirh=%d silah=%d sahip=%s sarjor=%d yedek=%d dusman=%d"):format(
    e.health, e.armor, w.selected, table.concat(owned, "+"), gun.clip, gun.reserve, campaign.enemies())
end

function game.map_start(name)
  start(name)
  map = name
  print("OLAY harita " .. name)
end

function game.save()
  local data = save()
  data.test_map = map
  return data
end

function game.load(data)
  load(data)
  last, map = nil, data.test_map
  print("OLAY yuklendi")
end

function game.player_input(player, command)
  bot.input(player, command, map)
  return input(player, command) or command.impulse == 200 or command.impulse == 201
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
