-- Speed measurement wrapper around the example's scripts/server/main.lua (copied to oyun.lua by hiz.py):
-- bot.lua plays both levels in real time, the length of every frame is kept, and written to the
-- console only after the level is over. It changes no rule, enemy or item, but heals the
-- bot after every hit, so that a run does not end early.
local game, bot, weapons, campaign = require("oyun"), require("bot"), require("weapons"), require("campaign")
local start, tick, input = game.map_start, game.tick, game.player_input
local told = 0
local map, state, began, fired, lines, part, at     -- lines: 50 frames each as text, numbers would not fit in Lua's 8 MB

function game.map_start(name)
  start(name)
  map, state, began, fired, lines, part, at = name, "bekle", engine.time(), -10, {}, {}, 1
  bot.told = nil
  print("OLC harita " .. name)
end

function game.player_input(player, command)
  local now = engine.time()
  if state == "bekle" and map ~= "oda1" and now - began > 1 then command.impulse = 200 end   -- oda1: hiz.py says when
  if state == "yazildi" then
    if map == "oda2" then print("OLC bitti"); state = "son" else command.impulse = 201; state = "cikis" end
  end
  bot.input(player, command, map)
  if command.impulse == 200 then state = "kos"; print("OLC basla") end
  if command.attack then fired = now end
  if state == "kos" and bot.told then state = "yaz" end
  return input(player, command) or command.impulse == 200 or command.impulse == 201
end

function game.tick(time, dt)
  if tick then tick(time, dt) end
  local p = engine.players()[1]
  local e, w = p and engine.get(p), p and weapons.players[p]
  if e and e.health > 0 and e.health < 100 then engine.player_set(p, { health = 100 }) end    -- the bot does not dodge
  if state == "kos" and e and w and math.abs(time - told) > 5 then     -- a sign of life every 5 seconds
    told = time
    print(("OLC saniye %.0f yer %.0f %.0f %.0f can %d silah %d sarjor %d yedek %d dusman %d"):format(time, e.origin.x, e.origin.y,
      e.origin.z, e.health, w.selected, w.ammo[2].clip, w.ammo[2].reserve, campaign.enemies()))
  end
  if state == "kos" then      -- negative: a fight, the bot fired within the last second
    part[#part + 1] = ("%.2f"):format((time - fired < 1 and -dt or dt) * 1000)
    if #part == 50 then lines[#lines + 1], part = table.concat(part, " "), {} end
  elseif state == "yaz" then
    if #part > 0 then lines[#lines + 1], part = table.concat(part, " "), {} end
    if lines[at] then print("KARE " .. map .. " " .. lines[at]) else state = "yazildi" end
    at = at + 1
  end
end

return game
