-- Yith Engine SDK: server rules. This file only connects the modules next to it:
--   campaign.lua  levels, locked exit, end screen        weapons.lua  axe and pistol (weapons_*.lua)
--   soldier.lua   first enemy                            pickups.lua  weapons, ammo and medkits on the floor
--   robot.lua     second enemy                           coins.lua    tokens, for maps without a lua_exit
-- On maps without a lua_exit:
-- Spinning tokens are placed around the player start; picking one up gives a
-- point. In addition, 2-4 skeletal soldiers (models/soldier.iqm) are placed on
-- valid floor spots far from info_player_start and out of initial player sight.

local coins   = require("coins")
local soldier = require("soldier")
local robot   = require("robot")

local weapons = require("weapons")
local pickups = require("pickups")
local campaign = require("campaign")
local game = { classes = {} }
-- Set legacy=false before map parsing to leave stock QC weapon/ammo classes alone.
pickups.install(game.classes, {legacy=true, custom_models=false})
campaign.install(game.classes)
robot.install(game.classes)
local score = {}          -- player id -> points
local total = 0
local tokens = {}         -- live token id -> {x, y, z}
local placed = {}         -- monster_soldier_lua entities the map itself places (made in map_start)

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
  weapons.precache()
  pickups.precache()
  engine.precache_model("progs/armor.mdl")
  engine.precache_sound("weapons/pkup.wav")
  engine.precache_sound("misc/talk.wav")
  soldier.precache()
  robot.precache()
end

function game.map_start(mapname)
  weapons.reset()
  pickups.map_start()
  soldier.reset()
  local from_map = placed
  placed = {}
  for _, id in ipairs(from_map) do soldier.make(id) end
  robot.map_start()
  if campaign.map_start(mapname) then
    print(("lua: campaign level %s, %d enemies"):format(mapname, campaign.enemies()))
    return
  end
  local start = engine.find("info_player_start")
  if not start then return end
  local start_ent = engine.get(start)
  if not start_ent or not start_ent.origin then return end

  -- 1. Token rule around info_player_start
  local ring = coins.ring(start_ent.origin, 5, 96)
  for _, pos in ipairs(ring) do place(pos) end
  total = #ring
  engine.net_set(0, "tokens_total", total)

  -- 2. Place 2-4 soldiers far from info_player_start and out of initial sight
  --    (only on maps that do not place their own)
  local start_yaw = (start_ent.angles and start_ent.angles.y) or 0
  local spots = {}
  if #from_map > 0 then
    print(("lua: %d tokens, %d soldiers placed by the map %s"):format(total, #from_map, mapname))
    return
  end
  spots = soldier.find_map_spots(start_ent.origin, start_yaw, 4)
  for _, spot in ipairs(spots) do
    soldier.spawn(spot, spot.yaw)
  end

  -- demo: one soldier down the first corridor, facing the player, so he is met right away
  local r = math.rad(start_yaw)
  local ahead = { x = start_ent.origin.x + math.cos(r) * 300, y = start_ent.origin.y + math.sin(r) * 300, z = start_ent.origin.z }
  local tr = engine.trace(start_ent.origin, ahead)
  if tr and not tr.startsolid and tr.fraction > 0.6 then
    local d = 300 * tr.fraction - 40
    soldier.spawn({ x = start_ent.origin.x + math.cos(r) * d, y = start_ent.origin.y + math.sin(r) * d, z = start_ent.origin.z }, start_yaw + 180)
    spots[#spots + 1] = true
  end

  print(("lua: %d tokens, %d soldiers spawned on %s"):format(total, #spots, mapname))
end

function game.player_join(player)
  weapons.join(player)
  score[player] = score[player] or 0
  show(player)
end

function game.player_leave(player)
  weapons.disconnect(player)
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
  return {
    total    = total,
    left     = left,
    slots    = slots,
    soldiers = soldier.save_state(),
    robots   = robot.save_state(),
    campaign = campaign.save_state(),
    weapons = weapons.save_state(),
    pickups = pickups.save_state()
  }
end

function game.load(data)
  tokens = {}
  total = data.total or 0
  for _, pos in ipairs(data.left or {}) do place(pos) end
  for s, n in pairs(data.slots or {}) do
    local p = engine.player(s)
    if p then score[p] = n; show(p) end
  end
  soldier.load_state(data.soldiers)
  robot.load_state(data.robots)
  weapons.load_state(data.weapons)
  pickups.load_state(data.pickups)
  campaign.load_state(data.campaign)
  engine.net_set(0, "tokens_total", total)
end

-- Classes the base game does not know: maps can place "lua_token" or "monster_soldier_lua" directly
game.classes.lua_token = function(id)
  coins.make(id, picked)
  total = total + 1
end

-- map entities spawn before precache / map_start: remember them, make them in map_start
game.classes.monster_soldier_lua = function(id)
  placed[#placed + 1] = id
end

game.classes.lua_soldier = game.classes.monster_soldier_lua

-- what the next level gets, read there with engine.persisted()
function game.persist(nextmap)
  return campaign.persist()
end

function game.player_input(player, input)
  campaign.player_input(input)
  weapons.player_input(player, input)
  local n = input.impulse or 0
  -- 0.6.3 forwards unconsumed impulses to QC. Keep weapon selection in Lua,
  -- but preserve stock cheat impulses 9/255 unless slot 9 is explicitly defined.
  return (n >= 1 and n <= 8) or (n == 9 and weapons.definitions[9] ~= nil)
    or n == 10 or n == 12 or n == 20
end

function game.player_spawn(player)
  weapons.player_spawn(player)
  campaign.player_spawn(player)
end

return game
