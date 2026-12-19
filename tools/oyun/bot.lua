-- Test player for the long parts of the two levels (copied next to the example's scripts by kapi.py).
-- It stands in for the hand on mouse and keyboard: it turns the view, walks (by setting the player's
-- velocity) and presses fire. Doors, switches, triggers, pickups and enemies are the game's own.
-- "impulse 200" starts it on the current level, "impulse 201" sends it into the exit it waits at.
local M = {}

local SPEED, CLOSE = 300, 20
local SIGHT, STAND = 1400, 450     -- fires at enemies up to SIGHT, stands still for those nearer than STAND
local PATHS = {     -- {x, y}; push = walk against a switch for a moment; wait = until impulse 201
  oda1 = {
    {400, 0}, {784, 0}, {784, 528}, {544, 528}, {544, 784}, {400, 784}, {400, 688}, {160, 880}, {160, 784},
    {112, 784, push = true}, {300, 784}, {544, 784}, {544, 1010}, {800, 1010}, {1184, 1008}, {1184, 768},
    {1312, 768}, {1728, 768}, {1728, 528}, {1728, 1008}, {1760, 768}, {2010, 768}, {2190, 768, wait = true}, {2290, 768},
  },
  oda2 = {
    {-256, 0}, {400, 0}, {528, 0}, {528, -256}, {528, 256}, {784, 256}, {784, 704}, {528, 704}, {1040, 704}, {1040, 768},
    {880, 780}, {784, 1000}, {784, 1088, push = true}, {784, 256}, {960, 200}, {960, -200}, {784, -256}, {784, -704},
    {528, -704}, {1040, -704}, {784, -800}, {784, -1000}, {784, -1088, push = true}, {784, -256}, {960, -160}, {1060, 0},
    {1232, 0}, {1400, 0}, {1584, 0}, {1584, -320}, {1584, 320}, {1620, 0}, {1850, 0}, {2100, 0}, {2208, -320},
    {2170, 0, wait = true}, {2280, 0},
  },
}
local path, at, since, pushed, go

-- where to aim: the chest, or the head over a crate; nil when both are covered
local function target(player, eye, id, o)
  for _, up in ipairs({ 34, 48 }) do
    local p = { x = o.x, y = o.y, z = o.z + up }
    if engine.trace(eye, p, player).ent == id then return p end
  end
end

local function enemy(player, eye)
  local best, near
  for _, class in ipairs({ "monster_soldier_lua", "monster_robot_lua" }) do
    local id = engine.find(class)
    while id do
      local e = engine.get(id)
      local p = e.health > 0 and target(player, eye, id, e.origin)
      if p then
        local d = math.sqrt((e.origin.x - eye.x) ^ 2 + (e.origin.y - eye.y) ^ 2)
        if d < (near or SIGHT) then best, near = p, d end
      end
      id = engine.find(class, id)
    end
  end
  return best, near
end

function M.input(player, input, mapname)
  local now = engine.time()
  if input.impulse == 200 then path, at, since, pushed, go = PATHS[mapname], 1, now, nil, false end
  if input.impulse == 201 then go = true end
  if not path then return end
  local aim, e = engine.aim(player), engine.get(player)
  local step, foe, away = path[at], enemy(player, aim.origin)
  local vx, vy = 0, 0
  if foe then
    local x, y, z = foe.x - aim.origin.x, foe.y - aim.origin.y, foe.z - aim.origin.z
    local d = math.sqrt(x * x + y * y + z * z)
    local yaw, pitch = math.deg(math.atan(y, x)), -math.deg(math.asin(z / d))
    local ready = (aim.forward.x * x + aim.forward.y * y + aim.forward.z * z) / d > 0.999
    engine.player_set(player, { angles = { x = pitch, y = yaw, z = 0 } })
    M.pressed = ready and not M.pressed             -- one click after the other
    input.attack, input.attack_pressed = M.pressed, M.pressed
  end
  if foe and away < STAND then
    since = now
  else
    local x, y = step[1] - e.origin.x, step[2] - e.origin.y
    local d = math.sqrt(x * x + y * y)
    if d > 1 then
      vx, vy = x / d * SPEED, y / d * SPEED
      if not foe then engine.player_set(player, { angles = { x = 0, y = math.deg(math.atan(y, x)), z = 0 } }) end
    end
    if step.push and d < CLOSE + 12 then pushed = pushed or now end
    local done = d < CLOSE and not step.push or pushed and now - pushed > 1
    if step.wait and done then
      vx, vy = 0, 0
      if not M.told then print(("OLAY yol bitti, saniye %.0f"):format(now)); M.told = true end
      done = go
    end
    if done then
      at, since, pushed = at + 1, now, nil
      if not path[at] then path = nil end
    elseif now - since > 20 and not step.wait then
      print(("OLAY takildi: adim %d, yer %.0f %.0f %.0f"):format(at, e.origin.x, e.origin.y, e.origin.z))
      path = nil
    end
  end
  engine.player_set(player, { velocity = { x = vx, y = vy, z = e.velocity.z } })
end

return M
