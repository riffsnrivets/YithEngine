-- Yith Engine — Soldier AI module (Task S, motor 0.5.7+)
-- States: idle, patrol, alert, attack, chase, pain, dead
-- Decision rate: 10 Hz (think 0.1 s) with randomized initial phase per soldier.

local soldier = {}

local sin, cos, atan, deg, rad, sqrt, abs, floor =
  math.sin, math.cos, math.atan, math.deg, math.rad, math.sqrt, math.abs, math.floor

-- Constants & tuning parameters
local THINK_DT        = 0.10   -- 10 decisions/sec per soldier
local SOLDIER_HEALTH  = 60
local MINS            = { -12, -12, 0 }
local MAXS            = { 12, 12, 52 }

local WALK_STEP       = 7.5    -- 75 units/sec in patrol
local RUN_STEP        = 15.0   -- 150 units/sec in chase
local SLOW_WALK_STEP  = 4.8    -- 48 units/sec when leg-injured (cannot run)
local LEG_SLOW_TIME   = 4.0    -- seconds of leg slow penalty after group 6/7 hit

local SIGHT_RANGE     = 1400.0 -- max visual detection distance
local HEAR_RANGE      = 220.0  -- 360-degree close awareness distance
local FOV_COS         = -0.15  -- ~197 degree front vision cone (cos(98.6 deg))
local ATTACK_MAX_DIST = 950.0  -- max distance to stay in stationary burst fire

local REACT_MIN       = 0.40   -- alert reaction delay min (s)
local REACT_MAX       = 0.70   -- alert reaction delay max (s)
local BURST_COUNT     = 3      -- 3-round burst in attack state
local BURST_COOLDOWN  = 0.60   -- pause between 3-round bursts (s)
local PAIN_DURATION   = 0.45   -- pain interruption length (s)
local PAIN_COOLDOWN   = 1.10   -- minimum interval between pain flinches (s)
local CHASE_TIMEOUT   = 7.50   -- max seconds to chase last seen pos without sight

-- Active soldier state table: id -> state record
local soldiers = {}

-- Pre-allocated sound lists
local SND_STEPS  = { "soldier/step1.wav",  "soldier/step2.wav" }
local SND_ALERTS = { "soldier/alert1.wav", "soldier/alert2.wav" }
local SND_PAINS  = { "soldier/pain1.wav",  "soldier/pain2.wav" }
local SND_DEATHS = { "soldier/death1.wav", "soldier/death2.wav" }
local SND_FIRE   = "soldier/fire.wav"

function soldier.precache()
  engine.precache_model("models/soldier.iqm")
  for i = 1, 2 do
    engine.precache_sound(SND_STEPS[i])
    engine.precache_sound(SND_ALERTS[i])
    engine.precache_sound(SND_PAINS[i])
    engine.precache_sound(SND_DEATHS[i])
  end
  engine.precache_sound(SND_FIRE)
end

-- Normalize angle to [0, 360)
local function norm_yaw(y)
  return y % 360.0
end

-- Shortest signed angle difference (target - current) in [-180, 180]
local function angle_diff(cur, tgt)
  local d = (tgt - cur) % 360.0
  if d > 180.0 then d = d - 360.0 end
  return d
end

-- Yaw in degrees from vector (dx, dy) in the engine (+X forward, +Y left)
local function vec_to_yaw(dx, dy)
  if dx == 0.0 and dy == 0.0 then return 0.0 end
  return deg(atan(dy, dx)) % 360.0
end

-- Horizontal distance between two {x, y, z} tables
local function dist2d(a, b)
  local dx = b.x - a.x
  local dy = b.y - a.y
  return sqrt(dx * dx + dy * dy)
end

local function dist3d(a, b)
  local dx = b.x - a.x
  local dy = b.y - a.y
  local dz = b.z - a.z
  return sqrt(dx * dx + dy * dy + dz * dz)
end

-- Start sequence only when changed (for looping anims) or when forced (one-shots)
local function set_seq(id, s, name, force)
  if force or s.anim ~= name then
    s.anim = name
    engine.seq(id, name)
  end
end

-- Smoothly rotate soldier toward target_yaw by at most max_step degrees
local function turn_towards(id, s, target_yaw, max_step)
  local diff = angle_diff(s.yaw, target_yaw)
  if abs(diff) <= max_step then
    s.yaw = norm_yaw(target_yaw)
  elseif diff > 0.0 then
    s.yaw = norm_yaw(s.yaw + max_step)
  else
    s.yaw = norm_yaw(s.yaw - max_step)
  end
  engine.set(id, { angles = { x = 0.0, y = s.yaw, z = 0.0 } })
  return abs(diff)
end

local function pick_two(list)
  return list[engine.random() < 0.5 and 1 or 2]
end

local function play_footstep(id, s, now, interval)
  if now >= s.next_step_time then
    s.step_toggle = (s.step_toggle == 1) and 2 or 1
    engine.sound(id, 4, SND_STEPS[s.step_toggle], 0.55, 1.2)
    s.next_step_time = now + interval
  end
end

-- Probe 2-3 walkable patrol points around `origin` using engine.trace
local function build_patrol_waypoints(origin, base_yaw, ignore_id)
  local wps = { { x = origin.x, y = origin.y, z = origin.z } }
  local angles = { base_yaw, base_yaw + 125.0, base_yaw - 125.0, base_yaw + 180.0 }
  local radii  = { 160.0, 110.0 }

  for _, a_deg in ipairs(angles) do
    if #wps >= 3 then break end
    local r_rad = rad(a_deg)
    local cx, cy = cos(r_rad), sin(r_rad)
    for _, dist in ipairs(radii) do
      local tx = origin.x + cx * dist
      local ty = origin.y + cy * dist
      local start_hi = { x = origin.x, y = origin.y, z = origin.z + 24.0 }
      local dest_hi  = { x = tx,       y = ty,       z = origin.z + 24.0 }
      local htr = engine.trace(start_hi, dest_hi, ignore_id)
      if htr and not htr.startsolid and htr.fraction >= 0.85 then
        local down = engine.trace(dest_hi, { x = tx, y = ty, z = origin.z - 128.0 }, ignore_id)
        if down and not down.startsolid and down.fraction < 1.0 and down.endpos then
          local dz = abs(down.endpos.z - origin.z)
          if dz <= 48.0 then
            wps[#wps + 1] = { x = tx, y = ty, z = down.endpos.z }
            break
          end
        end
      end
    end
  end

  -- Fallback if tight room: add small local offsets so patrol still walks 2-3 points
  if #wps < 2 then
    local r_rad = rad(base_yaw)
    wps[2] = { x = origin.x + cos(r_rad) * 48.0, y = origin.y + sin(r_rad) * 48.0, z = origin.z }
    wps[3] = { x = origin.x - cos(r_rad) * 48.0, y = origin.y - sin(r_rad) * 48.0, z = origin.z }
  end
  return wps
end

-- Find a visible live player (checks FOV or close hearing range + engine.can_see)
local function scan_for_player(id, s, self_origin, ignore_fov)
  local plist = engine.players and engine.players() or nil
  if not plist or #plist == 0 then return nil, nil end

  local r_rad = rad(s.yaw)
  local fx, fy = cos(r_rad), sin(r_rad)
  local best_id, best_ent, best_d2 = nil, nil, SIGHT_RANGE * SIGHT_RANGE

  for i = 1, #plist do
    local pid = plist[i]
    local pent = engine.get(pid)
    if pent and pent.origin and (not pent.health or pent.health > 0) then
      local dx = pent.origin.x - self_origin.x
      local dy = pent.origin.y - self_origin.y
      local dz = pent.origin.z - self_origin.z
      local d2 = dx * dx + dy * dy + dz * dz
      if d2 < best_d2 then
        local in_cone = ignore_fov or (d2 <= HEAR_RANGE * HEAR_RANGE)
        if not in_cone then
          local inv_d = 1.0 / sqrt(dx * dx + dy * dy + 1e-6)
          local dot = (dx * fx + dy * fy) * inv_d
          in_cone = (dot >= FOV_COS)
        end
        if in_cone and engine.can_see(id, pid) then
          best_id, best_ent, best_d2 = pid, pent, d2
        end
      end
    end
  end

  return best_id, best_ent
end

local function enter_alert(id, s, target_id, target_origin, now)
  s.target = target_id
  if target_origin then
    s.last_seen = { x = target_origin.x, y = target_origin.y, z = target_origin.z }
  end
  s.state = "alert"
  s.react_until = now + REACT_MIN + engine.random() * (REACT_MAX - REACT_MIN)
  set_seq(id, s, "idle", false)
  engine.sound(id, 2, pick_two(SND_ALERTS), 1.0, 1.0)
end

local function enter_attack(id, s, now)
  s.state = "attack"
  s.burst_left = BURST_COUNT
  s.next_shot_time = now + 0.10
  set_seq(id, s, "idle", false)
end

local function enter_chase(id, s, now)
  s.state = "chase"
  s.chase_until = now + CHASE_TIMEOUT
  s.blocked_ticks = 0
  local is_slow = now < s.leg_slow_until
  set_seq(id, s, is_slow and "walk" or "run", false)
end

-- Fire one round of the 3-shot burst from "muzzle" attachment toward target
local function fire_one_shot(id, s, self_origin, target_id, target_ent)
  set_seq(id, s, "shoot", true)
  -- one light per 3-round burst: a flash on every round lit the room like a strobe
  if s.burst_left == BURST_COUNT then engine.muzzleflash(id) end
  engine.sound(id, 1, SND_FIRE, 1.0, 0.8)

  local muz = engine.attachment(id, "muzzle")
  if not muz or not muz.x then
    local r_rad = rad(s.yaw)
    muz = {
      x = self_origin.x + cos(r_rad) * 18.0,
      y = self_origin.y + sin(r_rad) * 18.0,
      z = self_origin.z + 30.0
    }
  end

  local torig = target_ent.origin
  local tx, ty, tz = torig.x, torig.y, torig.z + 12.0
  local dx, dy, dz = tx - muz.x, ty - muz.y, tz - muz.z
  local dist = sqrt(dx * dx + dy * dy + dz * dz)
  if dist < 1.0 then dist = 1.0 end

  -- Accuracy drops with distance: ~82% at 100u, ~67% at 300u, ~46% at 600u, ~22% at 950u+
  local hit_prob = 0.88 - (dist / 950.0) * 0.66
  if hit_prob < 0.18 then hit_prob = 0.18 end
  if hit_prob > 0.88 then hit_prob = 0.88 end

  local will_hit = (engine.random() < hit_prob)
  local ux, uy, uz = dx / dist, dy / dist, dz / dist
  -- Right perpendicular vector in XY plane
  local rx, ry = -uy, ux

  local end_pt
  if will_hit then
    -- Tight spread aimed at player torso
    local jitter = (engine.random() - 0.5) * 6.0
    end_pt = {
      x = tx + rx * jitter,
      y = ty + ry * jitter,
      z = tz + (engine.random() - 0.5) * 6.0
    }
  else
    -- Distance-scaled angular miss offset so ray strikes behind/beside target
    local side = (engine.random() < 0.5) and -1.0 or 1.0
    local miss_ofs = side * (22.0 + dist * 0.06 * (0.5 + engine.random()))
    local miss_z   = (engine.random() - 0.5) * (18.0 + dist * 0.04)
    local reach    = dist + 160.0
    end_pt = {
      x = muz.x + ux * reach + rx * miss_ofs,
      y = muz.y + uy * reach + ry * miss_ofs,
      z = muz.z + uz * reach + miss_z
    }
  end

  local tr = engine.trace(muz, end_pt, id)
  local hit_target = false
  if will_hit then
    if tr and (tr.ent == target_id or tr.entity == target_id) then
      hit_target = true
    elseif not tr or (not tr.startsolid and (tr.fraction or 1.0) >= 0.85) then
      hit_target = true
    end
  end

  if hit_target then
    local dmg = 4 + floor(engine.random() * 5) -- 4..8 damage
    engine.damage(target_id, id, dmg)
    local bpos = (tr and tr.endpos) or { x = tx, y = ty, z = tz }
    engine.effect("blood", bpos)
  else
    local gpos = (tr and tr.endpos) or end_pt
    engine.effect("gunshot", gpos)
  end
end

-- Execute directional death sequence (death_fwd if hit from behind, death_back if hit from front)
local function kill_soldier(id, attacker, hit)
  local s = soldiers[id]
  if not s or s.state == "dead" then return end
  s.state = "dead"
  s.health = 0

  local e = engine.get(id)
  if e and e.angles and e.angles.y then
    s.yaw = e.angles.y
  end

  local r_rad = rad(s.yaw)
  local fx, fy = cos(r_rad), sin(r_rad)

  local dx, dy = 0.0, 0.0
  if hit and hit.dir then
    dx = hit.dir.x or hit.dir[1] or 0.0
    dy = hit.dir.y or hit.dir[2] or 0.0
  end
  if dx == 0.0 and dy == 0.0 and attacker and attacker > 0 and e and e.origin then
    local aent = engine.get(attacker)
    if aent and aent.origin then
      dx = e.origin.x - aent.origin.x
      dy = e.origin.y - aent.origin.y
    end
  end

  -- Compare hit.dir (incoming shot travel vector) with soldier's forward vector:
  -- dot > 0 means shot traveled in the same direction soldier faces (shot in the back) -> falls forward (death_fwd)
  -- dot <= 0 means shot came from in front of soldier -> knocked backward (death_back)
  local dot = fx * dx + fy * dy
  local death_seq = (dot > 0.0) and "death_fwd" or "death_back"
  s.death_seq = death_seq

  engine.takedamage(id, 0)
  engine.set(id, {
    solid = engine.SOLID_NOT or 0,
    movetype = engine.MOVETYPE_NONE or 0,
    health = 0
  })
  set_seq(id, s, death_seq, true)
  engine.sound(id, 2, pick_two(SND_DEATHS), 1.0, 0.9)
end

-- Try moving with engine.walkmove; if blocked in chase, try whisker angles (+/- 42 deg)
local function move_step(id, s, desired_yaw, dist, allow_whiskers)
  turn_towards(id, s, desired_yaw, 32.0)
  if engine.walkmove(id, s.yaw, dist) then
    s.blocked_ticks = 0
    return true
  end
  if allow_whiskers then
    local w1 = norm_yaw(desired_yaw + 42.0)
    if engine.walkmove(id, w1, dist * 0.85) then
      s.yaw = w1
      engine.set(id, { angles = { x = 0.0, y = s.yaw, z = 0.0 } })
      s.blocked_ticks = 0
      return true
    end
    local w2 = norm_yaw(desired_yaw - 42.0)
    if engine.walkmove(id, w2, dist * 0.85) then
      s.yaw = w2
      engine.set(id, { angles = { x = 0.0, y = s.yaw, z = 0.0 } })
      s.blocked_ticks = 0
      return true
    end
  end
  s.blocked_ticks = (s.blocked_ticks or 0) + 1
  return false
end

-- Main 10 Hz AI think callback
local function soldier_think(id)
  local s = soldiers[id]
  if not s or s.state == "dead" then return end

  local e = engine.get(id)
  if not e or not e.origin then
    soldiers[id] = nil
    return
  end
  if e.health and e.health <= 0 then
    kill_soldier(id, s.target or 0, s.last_hit)
    return
  end

  local now = engine.time()
  local orig = e.origin
  local st = s.state

  -- 1. PAIN STATE (short interruption while playing 'pain' sequence)
  if st == "pain" then
    local info = engine.seq_info(id)
    if now >= s.pain_until or (info and info.name == "pain" and info.done) then
      if s.target then
        local tent = engine.get(s.target)
        if tent and tent.origin and (not tent.health or tent.health > 0) then
          if engine.can_see(id, s.target) then
            s.last_seen = { x = tent.origin.x, y = tent.origin.y, z = tent.origin.z }
            enter_attack(id, s, now)
          else
            enter_chase(id, s, now)
          end
          engine.think(id, THINK_DT, soldier_think)
          return
        end
      end
      s.state = "idle"
      s.state_until = now + 2.0
      set_seq(id, s, "idle", false)
    end
    engine.think(id, THINK_DT, soldier_think)
    return
  end

  -- 2. IDLE STATE (stands guard, occasionally glances around, then patrols)
  if st == "idle" then
    set_seq(id, s, "idle", false)
    local pid, pent = scan_for_player(id, s, orig, false)
    if pid then
      enter_alert(id, s, pid, pent.origin, now)
      engine.think(id, THINK_DT, soldier_think)
      return
    end

    if now >= s.next_look_time then
      s.look_yaw = norm_yaw(s.home_yaw + (engine.random() - 0.5) * 110.0)
      s.next_look_time = now + 1.4 + engine.random() * 1.4
    end
    turn_towards(id, s, s.look_yaw, 18.0)

    if now >= s.state_until and #s.waypoints >= 2 then
      s.state = "patrol"
      s.blocked_ticks = 0
      set_seq(id, s, "walk", false)
    end
    engine.think(id, THINK_DT, soldier_think)
    return
  end

  -- 3. PATROL STATE (walks between 2-3 waypoints)
  if st == "patrol" then
    set_seq(id, s, "walk", false)
    local pid, pent = scan_for_player(id, s, orig, false)
    if pid then
      enter_alert(id, s, pid, pent.origin, now)
      engine.think(id, THINK_DT, soldier_think)
      return
    end

    local wp = s.waypoints[s.wp_index] or s.waypoints[1]
    local d = dist2d(orig, wp)
    if d <= 22.0 or s.blocked_ticks >= 3 then
      s.wp_index = (s.wp_index % #s.waypoints) + 1
      s.state = "idle"
      s.home_yaw = s.yaw
      s.look_yaw = s.yaw
      s.state_until = now + 1.8 + engine.random() * 1.5
      s.next_look_time = now + 0.9
      set_seq(id, s, "idle", false)
    else
      local target_yaw = vec_to_yaw(wp.x - orig.x, wp.y - orig.y)
      local step = (now < s.leg_slow_until) and SLOW_WALK_STEP or WALK_STEP
      if move_step(id, s, target_yaw, step, false) then
        play_footstep(id, s, now, 0.52)
      end
    end
    engine.think(id, THINK_DT, soldier_think)
    return
  end

  -- 4. ALERT STATE (spotted player: 0.4-0.7s reaction delay while tracking target)
  if st == "alert" then
    set_seq(id, s, "idle", false)
    local tent = s.target and engine.get(s.target) or nil
    if not tent or not tent.origin or (tent.health and tent.health <= 0) then
      s.target = nil
      s.state = "idle"
      s.state_until = now + 2.0
      engine.think(id, THINK_DT, soldier_think)
      return
    end

    if engine.can_see(id, s.target) then
      s.last_seen = { x = tent.origin.x, y = tent.origin.y, z = tent.origin.z }
    end
    if s.last_seen then
      local tyaw = vec_to_yaw(s.last_seen.x - orig.x, s.last_seen.y - orig.y)
      turn_towards(id, s, tyaw, 35.0)
    end

    if now >= s.react_until then
      if engine.can_see(id, s.target) then
        enter_attack(id, s, now)
      else
        enter_chase(id, s, now)
      end
    end
    engine.think(id, THINK_DT, soldier_think)
    return
  end

  -- 5. ATTACK STATE (stops, aims at player, fires 3-round burst; accuracy drops with distance)
  if st == "attack" then
    local tent = s.target and engine.get(s.target) or nil
    if not tent or not tent.origin or (tent.health and tent.health <= 0) then
      s.target = nil
      s.state = "idle"
      s.state_until = now + 2.0
      set_seq(id, s, "idle", false)
      engine.think(id, THINK_DT, soldier_think)
      return
    end

    local visible = engine.can_see(id, s.target)
    if visible then
      s.last_seen = { x = tent.origin.x, y = tent.origin.y, z = tent.origin.z }
    elseif s.burst_left <= 0 then
      -- Lost sight of player between bursts -> run to last seen position
      enter_chase(id, s, now)
      engine.think(id, THINK_DT, soldier_think)
      return
    end

    local aim_pos = visible and tent.origin or (s.last_seen or tent.origin)
    local tyaw = vec_to_yaw(aim_pos.x - orig.x, aim_pos.y - orig.y)
    local ang_err = turn_towards(id, s, tyaw, 36.0)

    if s.burst_left > 0 then
      if now >= s.next_shot_time and ang_err <= 28.0 then
        fire_one_shot(id, s, orig, s.target, tent)
        s.burst_left = s.burst_left - 1
        if s.burst_left > 0 then
          s.next_shot_time = now + 0.18
        else
          s.next_burst_time = now + BURST_COOLDOWN + engine.random() * 0.25
        end
      end
    else
      local info = engine.seq_info(id)
      if not info or info.name ~= "shoot" or info.done then
        set_seq(id, s, "idle", false)
      end
      if now >= s.next_burst_time then
        local d = dist3d(orig, tent.origin)
        if not visible or d > ATTACK_MAX_DIST then
          enter_chase(id, s, now)
        else
          s.burst_left = BURST_COUNT
          s.next_shot_time = now
        end
      end
    end

    engine.think(id, THINK_DT, soldier_think)
    return
  end

  -- 6. CHASE STATE (runs to last seen player position; slowed to walk if leg-injured)
  if st == "chase" then
    local tent = s.target and engine.get(s.target) or nil
    if tent and tent.origin and (not tent.health or tent.health > 0) then
      if engine.can_see(id, s.target) then
        s.last_seen = { x = tent.origin.x, y = tent.origin.y, z = tent.origin.z }
        if dist3d(orig, tent.origin) <= ATTACK_MAX_DIST then
          enter_attack(id, s, now)
          engine.think(id, THINK_DT, soldier_think)
          return
        end
      end
    else
      -- Scan for any other visible player
      local pid, pent = scan_for_player(id, s, orig, true)
      if pid then
        s.target = pid
        s.last_seen = { x = pent.origin.x, y = pent.origin.y, z = pent.origin.z }
        enter_attack(id, s, now)
        engine.think(id, THINK_DT, soldier_think)
        return
      end
    end

    local is_slow = (now < s.leg_slow_until)
    set_seq(id, s, is_slow and "walk" or "run", false)

    local goal = s.last_seen
    if not goal or now >= s.chase_until or s.blocked_ticks >= 8 or dist2d(orig, goal) <= 28.0 then
      -- Reached last known position or timed out -> return to idle/patrol
      s.state = "idle"
      s.home_yaw = s.yaw
      s.look_yaw = s.yaw
      s.state_until = now + 2.2
      s.next_look_time = now + 0.6
      set_seq(id, s, "idle", false)
    else
      local tyaw = vec_to_yaw(goal.x - orig.x, goal.y - orig.y)
      local step = is_slow and SLOW_WALK_STEP or RUN_STEP
      if move_step(id, s, tyaw, step, true) then
        play_footstep(id, s, now, is_slow and 0.52 or 0.34)
      end
    end

    engine.think(id, THINK_DT, soldier_think)
    return
  end
end

-- Damage event handler:
--   hit = { group = 1..7, part = "head"|"chest"|..., point = {x,y,z}, dir = {x,y,z} }
--   Group 1 (head) -> instant kill
--   Group 6/7 (legs) -> slows movement (cannot run for LEG_SLOW_TIME seconds)
local function on_soldier_damage(self, attacker, amount, hit)
  local s = soldiers[self]
  if not s or s.state == "dead" or s.in_headshot then return end

  local now = engine.time()
  s.last_hit = hit
  s.health = s.health - (amount or 0)

  if hit and hit.point then
    engine.effect("blood", hit.point)
  end

  if attacker and attacker > 0 and attacker ~= self then
    local aent = engine.get(attacker)
    if aent and aent.origin then
      s.target = attacker
      s.last_seen = { x = aent.origin.x, y = aent.origin.y, z = aent.origin.z }
    end
  end

  local grp  = hit and hit.group or 0
  local part = hit and hit.part or ""

  -- Headshot (group 1) -> instant kill!
  if grp == 1 or part == "head" then
    s.in_headshot = true
    kill_soldier(self, attacker, hit)
    s.in_headshot = false
    return
  end

  if s.health <= 0 then
    kill_soldier(self, attacker, hit)
    return
  end

  -- Leg shot (group 6 left leg, group 7 right leg) -> temporary slow / cannot run
  if grp == 6 or grp == 7
     or part == "left_leg" or part == "right_leg"
     or part == "thigh_l"  or part == "thigh_r"
     or part == "calf_l"   or part == "calf_r" then
    s.leg_slow_until = now + LEG_SLOW_TIME
    if s.state == "chase" then
      set_seq(self, s, "walk", false)
    end
  end

  -- Enter pain state (with cooldown to prevent permanent stunlock)
  if now >= s.next_pain_time then
    s.state = "pain"
    s.pain_until = now + PAIN_DURATION
    s.next_pain_time = now + PAIN_COOLDOWN
    set_seq(self, s, "pain", true)
    engine.sound(self, 2, pick_two(SND_PAINS), 1.0, 1.0)
  elseif s.state == "idle" or s.state == "patrol" then
    enter_alert(self, s, s.target, s.last_seen, now)
  end
end

local function on_soldier_die(self, attacker, hit)
  kill_soldier(self, attacker, hit)
end

-- Initialize an existing entity `id` as a soldier
function soldier.make(id, yaw, custom_health)
  local e = engine.get(id)
  local init_yaw = norm_yaw(yaw or (e and e.angles and e.angles.y) or 0.0)
  local hp = custom_health or SOLDIER_HEALTH

  engine.setmodel(id, "models/soldier.iqm")
  engine.setsize(id, MINS, MAXS)
  engine.set(id, {
    angles   = { x = 0.0, y = init_yaw, z = 0.0 },
    solid    = engine.SOLID_SLIDEBOX or 3,
    movetype = engine.MOVETYPE_STEP or 4,
    yaw_speed = 25
  })
  engine.droptofloor(id)
  engine.takedamage(id, hp)

  local after_drop = engine.get(id)
  local orig = (after_drop and after_drop.origin) or (e and e.origin) or { x = 0.0, y = 0.0, z = 0.0 }
  local now = engine.time()

  local s = {
    id              = id,
    state           = "idle",
    anim            = "idle",
    yaw             = init_yaw,
    home_yaw        = init_yaw,
    look_yaw        = init_yaw,
    health          = hp,
    waypoints       = build_patrol_waypoints(orig, init_yaw, id),
    wp_index        = 2,
    state_until     = now + 1.5 + engine.random() * 2.0,
    next_look_time  = now + 0.8 + engine.random() * 1.2,
    react_until     = 0.0,
    burst_left      = 0,
    next_shot_time  = 0.0,
    next_burst_time = 0.0,
    pain_until      = 0.0,
    next_pain_time  = 0.0,
    leg_slow_until  = 0.0,
    chase_until     = 0.0,
    next_step_time  = 0.0,
    step_toggle     = 1,
    blocked_ticks   = 0,
    target          = nil,
    last_seen       = nil,
    last_hit        = nil,
    in_headshot     = false
  }
  soldiers[id] = s

  engine.seq(id, "idle")
  engine.on(id, "damage", on_soldier_damage)
  engine.on(id, "die", on_soldier_die)

  -- Stagger initial think across [0.01, 0.11]s so multiple soldiers never spike the same frame
  local offset = 0.01 + engine.random() * THINK_DT
  engine.think(id, offset, soldier_think)
  return id
end

-- Spawn a new soldier at `pos` with heading `yaw`
function soldier.spawn(pos, yaw, custom_health)
  local id = engine.spawn("monster_soldier_lua")
  local spawn_yaw = yaw or (pos and pos.yaw) or 0.0
  engine.set(id, {
    origin = { x = pos.x, y = pos.y, z = pos.z },
    angles = { x = 0.0, y = spawn_yaw, z = 0.0 }
  })
  return soldier.make(id, spawn_yaw, custom_health)
end

-- Find 2-4 valid floor spots far from `start_origin` and out of the player's initial sight
function soldier.find_map_spots(start_origin, start_yaw, max_count)
  max_count = max_count or 4
  local player_eye = { x = start_origin.x, y = start_origin.y, z = start_origin.z + 22.0 }
  local sy_rad = rad(start_yaw or 0.0)
  local pfx, pfy = cos(sy_rad), sin(sy_rad)

  local occluded_spots = {}
  local fallback_spots = {}

  local function evaluate_candidate(px, py, pz)
    local dx = px - start_origin.x
    local dy = py - start_origin.y
    local d2 = dx * dx + dy * dy
    if d2 < 240.0 * 240.0 then return end -- Must be far from info_player_start

    -- Find floor via downward trace
    local high = { x = px, y = py, z = pz + 32.0 }
    local low  = { x = px, y = py, z = pz - 320.0 }
    local down = engine.trace(high, low)
    if not down or down.startsolid or (down.fraction or 1.0) >= 1.0 or not down.endpos then
      return
    end
    local floor_z = down.endpos.z

    -- Verify 52-unit headroom so the soldier box fits cleanly
    local foot = { x = px, y = py, z = floor_z + 2.0 }
    local head = { x = px, y = py, z = floor_z + 54.0 }
    local up = engine.trace(foot, head)
    if up and (up.startsolid or (up.fraction or 1.0) < 1.0) then
      return
    end

    -- Check spacing against already collected spots
    local cand = { x = px, y = py, z = floor_z, yaw = vec_to_yaw(-dx, -dy) }
    for _, existing in ipairs(occluded_spots) do
      if dist2d(cand, existing) < 120.0 then return end
    end
    for _, existing in ipairs(fallback_spots) do
      if dist2d(cand, existing) < 120.0 then return end
    end

    -- Check if occluded from info_player_start's initial line of sight
    local cand_eye = { x = px, y = py, z = floor_z + 46.0 }
    local los = engine.trace(player_eye, cand_eye)
    local wall_blocked = (los and not los.startsolid and (los.fraction or 1.0) < 0.97)
    if wall_blocked then
      occluded_spots[#occluded_spots + 1] = cand
    else
      -- Behind player's initial facing direction (outside initial front view)
      local inv_d = 1.0 / sqrt(d2)
      local dot = (dx * pfx + dy * pfy) * inv_d
      if dot < -0.15 and d2 >= 280.0 * 280.0 then
        fallback_spots[#fallback_spots + 1] = cand
      end
    end
  end

  -- 1. Probe around existing map anchor entities far from start
  local anchor_classes = {
    "path_corner", "info_player_deathmatch", "item_shells",
    "item_health", "item_spikes", "item_armor1", "weapon_supershotgun",
    "weapon_nailgun", "light"
  }
  for _, cname in ipairs(anchor_classes) do
    if #occluded_spots >= max_count then break end
    local ent_id = engine.find(cname)
    local guard = 0
    while ent_id and guard < 24 do
      guard = guard + 1
      local ent = engine.get(ent_id)
      if ent and ent.origin then
        evaluate_candidate(ent.origin.x, ent.origin.y, ent.origin.z)
        if #occluded_spots >= max_count then break end
      end
      ent_id = engine.find(cname, ent_id)
    end
  end

  -- 2. Cast radial & bent-corridor rays from start_origin using engine.trace
  if #occluded_spots < max_count then
    local num_dirs = 12
    for i = 1, num_dirs do
      if #occluded_spots >= max_count then break end
      local ang = (i - 1) * (360.0 / num_dirs) + 15.0
      local r1 = rad(ang)
      local c1, s1 = cos(r1), sin(r1)
      local p_end = {
        x = start_origin.x + c1 * 640.0,
        y = start_origin.y + s1 * 640.0,
        z = start_origin.z + 24.0
      }
      local tr1 = engine.trace(player_eye, p_end)
      local frac1 = (tr1 and tr1.fraction) or 1.0
      local reach1 = 640.0 * frac1 - 36.0
      if reach1 >= 250.0 then
        local mid_x = start_origin.x + c1 * reach1
        local mid_y = start_origin.y + s1 * reach1
        local mid_z = (tr1 and tr1.endpos and tr1.endpos.z) or (start_origin.z + 24.0)

        -- Dogleg rays (+75 deg and -75 deg) around corners so spot is hidden from start LOS
        for _, turn_deg in ipairs({ 75.0, -75.0, 110.0, -110.0 }) do
          local r2 = rad(ang + turn_deg)
          local c2, s2 = cos(r2), sin(r2)
          local corner_end = {
            x = mid_x + c2 * 320.0,
            y = mid_y + s2 * 320.0,
            z = mid_z
          }
          local tr2 = engine.trace({ x = mid_x, y = mid_y, z = mid_z }, corner_end)
          local frac2 = (tr2 and tr2.fraction) or 1.0
          local reach2 = 320.0 * frac2 - 32.0
          if reach2 >= 96.0 then
            evaluate_candidate(mid_x + c2 * reach2, mid_y + s2 * reach2, mid_z)
          end
        end
        evaluate_candidate(mid_x, mid_y, mid_z)
      end
    end
  end

  local out = {}
  for i = 1, #occluded_spots do
    if #out >= max_count then break end
    out[#out + 1] = occluded_spots[i]
  end
  for i = 1, #fallback_spots do
    if #out >= max_count then break end
    out[#out + 1] = fallback_spots[i]
  end
  return out
end

-- Soldiers still standing
function soldier.alive()
  local n = 0
  for id, s in pairs(soldiers) do
    if s.state ~= "dead" and engine.get(id) then n = n + 1 end
  end
  return n
end

-- Serialize live soldiers for savegame
function soldier.save_state()
  local list = {}
  for id, s in pairs(soldiers) do
    if s.state ~= "dead" and s.health > 0 then
      local e = engine.get(id)
      if e and e.origin then
        list[#list + 1] = {
          x      = e.origin.x,
          y      = e.origin.y,
          z      = e.origin.z,
          yaw    = floor(s.yaw + 0.5),
          health = s.health
        }
      end
    end
  end
  table.sort(list, function(a, b) return a.x < b.x or (a.x == b.x and a.y < b.y) end)
  return list
end

-- Restore live soldiers from savegame table
function soldier.load_state(list)
  soldiers = {}
  for _, item in ipairs(list or {}) do
    soldier.spawn(item, item.yaw or 0, item.health or SOLDIER_HEALTH)
  end
end

function soldier.get_state(id)
  return soldiers[id]
end

function soldier.reset()
  soldiers = {}
end

return soldier
