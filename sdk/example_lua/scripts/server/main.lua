-- Zero Engine SDK example: a score rule written in Lua, running next to the
-- QuakeC game. Spinning tokens are placed around the player start; picking one
-- up gives a point. The rule lives here; the HUD for it in scripts/client/.
-- Shows: precache, map_start, entity think/touch, per-player net values for the
-- client HUD, and save/load of the rule's own state.

local coins = require("coins")

local game = { classes = {} }
local score = {}          -- player id -> points
local total = 0
local tokens = {}         -- live token id -> {x, y, z}

local function show(player)
  engine.net_set(player, "tokens", score[player] or 0)
end

local function picked(player, id)
  tokens[id] = nil
  score[player] = (score[player] or 0) + 1
  show(player)
  if score[player] == total then
    engine.centerprint(player, "ALL " .. total .. " TOKENS!\n\nscore rule written in Lua")
    engine.sound(player, 0, "misc/talk.wav", 1, 1)
  end
end

local function place(pos)
  local id = coins.spawn(pos, picked)
  tokens[id] = { x = pos.x, y = pos.y, z = pos.z }
end

function game.precache(mapname)
  engine.precache_model("progs/armor.mdl")
  engine.precache_sound("weapons/pkup.wav")
  engine.precache_sound("misc/talk.wav")
end

function game.map_start(mapname)
  local start = engine.find("info_player_start")
  if not start then return end
  local ring = coins.ring(engine.get(start).origin, 5, 96)
  for _, pos in ipairs(ring) do place(pos) end
  total = #ring
  engine.net_set(0, "tokens_total", total)
  print(("lua: %d tokens around the start of %s"):format(total, mapname))
end

function game.player_join(player)
  score[player] = score[player] or 0
  show(player)
end

function game.player_leave(player)
  score[player] = nil
end

-- savegame: only plain data. Entity ids change across a load, player slots
-- (engine.slot / engine.player) do not, so scores are stored per slot.
function game.save()
  local left, slots = {}, {}
  for _, pos in pairs(tokens) do left[#left + 1] = pos end
  table.sort(left, function(a, b) return a.x < b.x or (a.x == b.x and a.y < b.y) end)
  for p, n in pairs(score) do
    local s = engine.slot(p)
    if s then slots[s] = n end
  end
  return { total = total, left = left, slots = slots }
end

function game.load(data)
  total = data.total or 0
  for _, pos in ipairs(data.left or {}) do place(pos) end
  for s, n in pairs(data.slots or {}) do
    local p = engine.player(s)
    if p then score[p] = n; show(p) end
  end
  engine.net_set(0, "tokens_total", total)
end

-- a class QuakeC does not know: maps can place "lua_token" entities directly
game.classes.lua_token = function(id)
  coins.make(id, picked)
  total = total + 1
end

return game
