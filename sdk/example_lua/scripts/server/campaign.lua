-- The example's small game: maps that hold a "lua_exit" play as levels one after the other.
--   * a new game starts with the axe only; the pistol lies in the first level
--   * lua_exit opens when no enemy is left; "target" names the next map, without it the game ends
--   * weapons and ammo go along through game.persist / engine.persisted
-- Maps without a lua_exit (zero_test1) keep the token rules of main.lua.
local soldier = require("soldier")
local robot = require("robot")
local weapons = require("weapons")

local M = {}
local FIRST = "oda1"        -- the end screen starts here again
local exits = {}            -- live lua_exit id -> {x, y, z, next}
local pending = {}          -- lua_exit entities of the map, made in map_start
local level                 -- map name while a campaign level runs
local ended, ended_at       -- the end screen is up, since when
local told_at = -10

local function publish()
  engine.net_set(0, "campaign", level and 1 or 0)
  engine.net_set(0, "the_end", ended and 1 or 0)
end

-- soldiers and robots still standing, also those behind closed doors
function M.enemies() return soldier.alive() + robot.alive() end

local function goal()
  local n = M.enemies()
  engine.net_set(0, "goal", n > 0 and ("ENEMIES LEFT: %d"):format(n) or "GO TO THE EXIT")
end

local function leave(self, player)
  local exit, e = exits[self], engine.get(player)
  if ended or not exit or not engine.slot(player) or not e or e.health <= 0 then return end
  if M.enemies() > 0 then
    if engine.time() - told_at > 2 then
      told_at = engine.time()
      engine.centerprint(player, ("The exit is locked.\n\nEnemies left: %d"):format(M.enemies()))
    end
  elseif exit.next ~= "" then
    engine.changelevel(exit.next)
  else
    ended, ended_at = true, engine.time()
    engine.sound(player, 0, "misc/talk.wav", 1, 1)
    publish()
  end
end

local function watch(id)
  goal()
  engine.think(id, 0.2, watch)
end

local function make(id, pos, next)
  exits[id] = { x = pos.x, y = pos.y, z = pos.z, next = next or "" }
  engine.setsize(id, { -24, -48, 0 }, { 24, 48, 96 })
  engine.set(id, { origin = pos, solid = engine.SOLID_TRIGGER, movetype = engine.MOVETYPE_NONE })
  engine.on(id, "touch", leave)
  engine.think(id, 0.2, watch)
end

function M.install(classes)
  classes.lua_exit = function(id) pending[#pending + 1] = id end
end

function M.active() return level ~= nil end

-- true when this map is a campaign level; before any player joins
function M.map_start(mapname)
  if #pending == 0 then return false end
  level, ended = mapname, nil
  weapons.start_with({ 1 })
  local carried = engine.persisted()
  if carried then weapons.carry(carried.weapons) end
  for _, id in ipairs(pending) do
    local e = engine.get(id)
    make(id, e.origin, e.target)
  end
  pending = {}
  publish()
  goal()
  return true
end

-- the first level always starts healthy, also after the end screen
function M.player_spawn(player)
  if not level or engine.persisted() then return end
  local e = engine.get(player)
  if e and e.health > 0 then engine.player_set(player, { health = 100, armor = 0 }) end
end

function M.player_input(input)
  if ended and input.attack_pressed and engine.time() > ended_at + 1 then engine.changelevel(FIRST) end
end

function M.persist()
  if level and not ended then return { weapons = weapons.save_state() } end
end

function M.save_state()
  if not level then return nil end
  local out = { level = level, ended = ended, exits = {} }
  for _, e in pairs(exits) do out.exits[#out.exits + 1] = e end
  table.sort(out.exits, function(a, b) return a.x < b.x or (a.x == b.x and a.y < b.y) end)
  return out
end

function M.load_state(data)
  level, ended, exits, pending = nil, nil, {}, {}
  if data then
    level, ended, ended_at = data.level, data.ended, engine.time()
    weapons.start_with({ 1 })
    for _, e in ipairs(data.exits) do
      make(engine.spawn("lua_exit"), { x = e.x, y = e.y, z = e.z }, e.next)
    end
    goal()
  end
  publish()
end

return M
