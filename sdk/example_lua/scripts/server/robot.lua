-- The example's second enemy: a slow, tough robot (models/robot.iqm, map class "monster_robot_lua").
-- It walks at the player, stops, lights up, aims and fires one heavy shot. The aim is fixed when the
-- shot animation starts, so a player who keeps moving is missed: step aside, then shoot back.
-- Same functions as soldier.lua: precache, make, spawn, alive, save_state, load_state, reset.

local M = {}

local HEALTH     = 120
local THINK      = 0.1      -- seconds between decisions
local STEP       = 7        -- units per decision
local SIGHT      = 1200     -- sees the player this far, in front of it
local HEARING    = 250      -- ... and this far in every direction
local RANGE      = 600      -- fires from here, walks closer otherwise
local LIGHT_UP   = 0.6      -- warning before the shot
local AIM        = 0.3      -- from the fixed aim to the shot: the muzzle flash frame of "attack"
local RELOAD     = 1.6
local DAMAGE     = 20

local MODEL      = "models/robot.iqm"
local SND_WAKE, SND_CHARGE, SND_FIRE = "enforcer/sight1.wav", "weapons/lstart.wav", "enforcer/enfire.wav"
local SND_STEP   = { "soldier/step1.wav", "soldier/step2.wav" }

local robots = {}           -- live robot id -> its state
local pending = {}          -- robots of the map, made in map_start

local function yaw_to(from, to)
  return math.deg(math.atan(to.y - from.y, to.x - from.x)) % 360
end

local function distance(a, b)
  return math.sqrt((a.x - b.x) ^ 2 + (a.y - b.y) ^ 2 + (a.z - b.z) ^ 2)
end

local function alive(player)
  local e = player and engine.get(player)
  return e and e.health > 0 and e or nil
end

-- the nearest player it can see; a robot that is awake also sees behind itself
local function look(id, r, origin)
  local best, near
  for _, p in ipairs(engine.players()) do
    local e = alive(p)
    local d = e and distance(origin, e.origin)
    if d and d < (near or SIGHT) and engine.can_see(id, p) then
      local off = math.abs((yaw_to(origin, e.origin) - r.yaw + 180) % 360 - 180)
      if r.awake or d < HEARING or off < 100 then best, near = p, d end
    end
  end
  return best, near
end

local function turn(id, r, yaw, most)
  local off = (yaw - r.yaw + 180) % 360 - 180
  r.yaw = (r.yaw + math.max(-most, math.min(most, off))) % 360
  engine.set(id, { angles = { x = 0, y = r.yaw, z = 0 } })
end

local function animate(id, r, name)
  if r.anim ~= name then
    r.anim = name
    engine.seq(id, name)
  end
end

local function wake(id, r)
  if r.awake then return end
  r.awake = true
  r.next_shot = engine.time() + 0.8
  engine.sound(id, 2, SND_WAKE, 1, 1)
end

local function walk(id, r, origin)
  animate(id, r, "walk")
  local yaw = yaw_to(origin, r.goal)
  turn(id, r, yaw, 25)
  -- straight on, or past the obstacle on one side
  local moved = engine.walkmove(id, yaw, STEP) or engine.walkmove(id, yaw + 50, STEP) or engine.walkmove(id, yaw - 50, STEP)
  r.steps = r.steps + 1
  if moved and r.steps % 5 == 0 then
    engine.sound(id, 4, SND_STEP[r.steps // 5 % 2 + 1], 0.8, 1)
  end
end

local function shoot(id, r, origin)
  local from = engine.attachment(id, "muzzle") or { x = origin.x, y = origin.y, z = origin.z + 40 }
  local d = math.max(1, distance(from, r.aim))
  local far = {}
  for _, k in ipairs({ "x", "y", "z" }) do far[k] = from[k] + (r.aim[k] - from[k]) * (d + 400) / d end
  local hit = engine.trace(from, far, id)
  engine.sound(id, 1, SND_FIRE, 1, 0.8)
  if hit.ent and engine.slot(hit.ent) then
    engine.damage(hit.ent, id, DAMAGE)
  else
    engine.effect("spark", hit.endpos)
  end
end

local function think(id)
  local r, e = robots[id], engine.get(id)
  if not r or not e then return end
  engine.think(id, THINK, think)
  local now = engine.time()

  if r.state == "light" then                        -- warning: it stands and turns with the player
    local p = alive(r.target)
    if p then
      r.aim = { x = p.origin.x, y = p.origin.y, z = p.origin.z + 8 }
      turn(id, r, yaw_to(e.origin, r.aim), 20)
    end
    if now >= r.until_time then
      r.state, r.until_time = "aim", now + AIM
      animate(id, r, "attack")
    end
  elseif r.state == "aim" then                      -- r.aim does not change any more
    if now >= r.until_time then
      shoot(id, r, e.origin)
      engine.set(id, { effects = 0 })
      r.state, r.until_time, r.next_shot = "rest", now + 0.5, now + RELOAD
    end
  elseif r.state == "rest" then
    if now >= r.until_time then r.state = "free" end
  else
    local player, d = look(id, r, e.origin)
    if player then
      local p = engine.get(player).origin
      wake(id, r)
      r.target, r.goal = player, { x = p.x, y = p.y, z = p.z }
    end
    if player and d < RANGE and now >= r.next_shot then
      r.state, r.until_time = "light", now + LIGHT_UP
      animate(id, r, "idle")
      engine.set(id, { effects = engine.EF_DIMLIGHT })
      engine.sound(id, 1, SND_CHARGE, 0.7, 1)
    elseif r.goal and (player and d or distance(e.origin, r.goal)) > 90 then
      walk(id, r, e.origin)                         -- also to where the player was last seen
    else
      animate(id, r, "idle")
    end
  end
end

local function die(id)
  if not robots[id] then return end
  robots[id] = nil
  local o = engine.get(id).origin
  engine.takedamage(id, 0)
  engine.effect("explosion", { x = o.x, y = o.y, z = o.z + 32 })
  engine.setmodel(id, "")
  engine.set(id, { solid = engine.SOLID_NOT, effects = 0 })
  engine.think(id, 0.1, engine.remove)              -- not here: the damage code still looks at it
end

local function hurt(id, attacker)
  local r, a = robots[id], alive(attacker)
  if not r or not a then return end
  wake(id, r)
  r.goal = { x = a.origin.x, y = a.origin.y, z = a.origin.z }
end

function M.make(id, yaw, health, awake)
  local e = engine.get(id)
  robots[id] = { yaw = yaw or e.angles.y, anim = "idle", state = "free", awake = awake or false,
                 next_shot = engine.time() + 0.8, steps = 0 }
  engine.setmodel(id, MODEL)
  engine.setsize(id, { -14, -14, 0 }, { 14, 14, 58 })
  engine.set(id, { angles = { x = 0, y = robots[id].yaw, z = 0 } })
  engine.takedamage(id, health or HEALTH)
  engine.droptofloor(id)
  engine.seq(id, "idle")
  engine.on(id, "damage", hurt)
  engine.on(id, "die", die)
  engine.think(id, 0.01 + engine.random() * THINK, think)
end

function M.spawn(pos, yaw, health, awake)
  local id = engine.spawn("monster_robot_lua")
  engine.set(id, { origin = { x = pos.x, y = pos.y, z = pos.z } })
  M.make(id, yaw or 0, health, awake)
  return id
end

-- map entities come before precache and map_start: remember them
function M.install(classes)
  classes.monster_robot_lua = function(id) pending[#pending + 1] = id end
end

-- only on maps that hold one
function M.precache()
  if #pending == 0 then return end
  engine.precache_model(MODEL)
  for _, s in ipairs({ SND_WAKE, SND_CHARGE, SND_FIRE, SND_STEP[1], SND_STEP[2] }) do engine.precache_sound(s) end
end

function M.map_start()
  for _, id in ipairs(pending) do M.make(id) end
  pending = {}
end

function M.alive()
  local n = 0
  for _ in pairs(robots) do n = n + 1 end
  return n
end

-- a shot that is being prepared is not saved: the robot starts it again
function M.save_state()
  local out = {}
  for id, r in pairs(robots) do
    local e = engine.get(id)
    if e then
      out[#out + 1] = { x = e.origin.x, y = e.origin.y, z = e.origin.z, yaw = r.yaw, health = e.health, awake = r.awake }
    end
  end
  table.sort(out, function(a, b) return a.x < b.x or (a.x == b.x and a.y < b.y) end)
  return out
end

function M.load_state(list)
  M.reset()
  for _, r in ipairs(list or {}) do M.spawn(r, r.yaw, r.health, r.awake) end
end

function M.reset() robots, pending = {}, {} end

return M
