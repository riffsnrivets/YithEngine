-- Command-driven authoritative FSM. No tick timer and no render-frame clock.
local M = { definitions = {}, players = {} }
function M.register(def)
  assert(def.slot >= 1 and def.slot <= 9 and not M.definitions[def.slot])
  M.definitions[def.slot] = def
end
-- Flat mirrors are generated from weapons/*.lua by run_tests.cmd because
-- 0.6.2 require accepts [a-z0-9_] only; no loader/API extension is necessary.
M.register(require("weapons_axe"))
M.register(require("weapons_pistol"))
local function publish(p, s)
  local ammo = s.ammo[s.selected]
  local clip, reserve = ammo.clip or 0, ammo.reserve or 0
  if s.sent_clip ~= clip then engine.net_set(p, "ammo_clip", clip); s.sent_clip = clip end
  if s.sent_reserve ~= reserve then engine.net_set(p, "ammo_reserve", reserve); s.sent_reserve = reserve end
end
local function enter(p, s, phase, at, sequence)
  local d = M.definitions[s.selected]
  s.phase = phase
  engine.viewanim(p, sequence or phase, true)
  local info = engine.viewanim_info(p)
  local duration = d[phase] or 0
  -- Idle loops do not block input; reject stale/missing animation metadata.
  if phase ~= "idle" and info and info.name == (sequence or phase)
      and type(info.duration) == "number" and info.duration > 0
      and info.duration < math.huge then duration = info.duration end
  if phase == "fire" then duration = math.max(duration, d.interval, d.hit_delay or 0) end
  s.until_time = at + duration
end
function M.precache()
  for slot = 1, 9 do
    local d = M.definitions[slot]
    if d then
      engine.precache_model(d.model)
      if d.empty_sound then engine.precache_sound(d.empty_sound) end
    end
  end
  engine.claim_weapons(true)
end
M.initial, M.carried = {true, true}, {}
function M.reset()
  M.players, M.initial, M.carried = {}, {true, true}, {}
  engine.claim_weapons(true) -- again: a loaded game has a new Lua context, and precache does not run in it
end
-- map_start: which slots a new player owns (the last one is in hand), default axe and pistol
function M.start_with(slots)
  M.initial = {}
  for _, slot in ipairs(slots) do M.initial[slot] = true end
end
-- map_start: the previous level's save_state; its players keep their weapons when they join
function M.carry(state) M.carried = state and state.slots or {} end
function M.join(p)
  if M.players[p] then return end
  local s = { phase = "draw", clock = engine.time(), ammo = {}, owned = {}, swing = 0 }
  local old = M.carried[engine.slot(p) or 0]
  for slot = 1, 9 do
    local d = M.definitions[slot]
    if d then
      local initial = M.initial[slot]
      s.owned[slot] = initial
      if initial then s.selected = slot end
      s.ammo[slot] = {clip = d.magazine and (initial and d.magazine or 0),
        reserve = d.magazine and (initial and d.reserve or 0)}
      if old and old.ammo[slot] then
        s.owned[slot] = old.owned[slot]
        s.ammo[slot] = {clip = old.ammo[slot].clip, reserve = old.ammo[slot].reserve}
      end
    end
  end
  if old and M.definitions[old.selected] and s.owned[old.selected] then s.selected = old.selected end
  M.players[p] = s
  engine.viewmodel(p, M.definitions[s.selected].model)
  enter(p, s, "draw", s.clock)
  publish(p, s)
end
function M.leave(p) M.players[p] = nil end
function M.disconnect(p)
  M.leave(p)
  M.carried[engine.slot(p) or 0] = nil -- the next player in this slot is someone else
end
function M.has(p, slot)
  local s = M.players[p]
  return s ~= nil and s.owned[slot] == true
end
function M.give_ammo(p, slot, n)
  local d = M.definitions[slot]
  if not d or not d.magazine then return 0 end
  assert(type(n) == "number" and n >= 0 and n < math.huge, "invalid ammo amount")
  M.join(p)
  local s = M.players[p]
  local a = s.ammo[slot]
  local taken = math.min(math.floor(n), math.max(0, d.max_reserve - a.reserve))
  a.reserve = a.reserve + taken
  if s.selected == slot then publish(p, s) end
  return taken
end
-- Returns (newly_owned, ammo_added). A new gun comes with one loaded magazine;
-- duplicate guns contribute pickup_ammo to reserve, never refill the magazine.
function M.give_weapon(p, slot)
  local d = M.definitions[slot]
  if not d then return false, 0 end
  M.join(p)
  local s = M.players[p]
  if s.owned[slot] then return false, M.give_ammo(p, slot, d.pickup_ammo or 0) end
  s.owned[slot] = true
  local a = s.ammo[slot]
  local n = d.magazine and math.max(0, d.magazine - a.clip) or 0
  if d.magazine then a.clip = a.clip + n end
  if s.selected == slot then publish(p, s) end
  return true, n
end
function M.player_spawn(p)
  if engine.cvar("deathmatch") ~= 0 then M.leave(p) end
  M.join(p)
end
local function reload(p, s, at)
  local d, a = M.definitions[s.selected], s.ammo[s.selected]
  if d.magazine and a.clip < d.magazine and a.reserve > 0 then
    enter(p, s, "reload", at); return true
  end
  return false
end
local function advance(p, s, now)
  -- At most fire->reload->idle or holster->draw->idle; never auto-fire catchup.
  for _ = 1, 8 do
    local d = M.definitions[s.selected]
    if s.hit_at and now + 1e-9 >= s.hit_at then
      s.hit_at = nil -- consume before side effects, also persisted by save_state
      d.shoot(p, s, d)
    end
    if s.phase == "idle" or now + 1e-9 < s.until_time then break end
    local at, phase = s.until_time, s.phase
    if phase == "holster" then
      s.selected, s.pending = s.pending, nil
      engine.viewmodel(p, M.definitions[s.selected].model)
      publish(p, s); enter(p, s, "draw", at)
    elseif phase == "reload" then
      local a = s.ammo[s.selected]
      local n = math.min(d.magazine - a.clip, a.reserve)
      a.clip, a.reserve = a.clip + n, a.reserve - n
      publish(p, s)
      enter(p, s, s.pending and "holster" or "idle", at)
    elseif s.pending then
      enter(p, s, "holster", at)
    elseif phase == "fire" and d.magazine and s.ammo[s.selected].clip == 0
        and reload(p, s, at) then
      -- Transfer ammunition only when reload completes.
    else enter(p, s, "idle", at) end
  end
end
local function select_slot(s, impulse)
  if impulse >= 1 and impulse <= 9 then return M.definitions[impulse] and s.owned[impulse] and impulse end
  if impulse == 10 or impulse == 12 then
    local step = impulse == 10 and 1 or -1
    for n = 1, 9 do
      local slot = (s.selected - 1 + step * n) % 9 + 1
      if M.definitions[slot] and s.owned[slot] then return slot end
    end
  end
end
function M.player_input(p, input)
  M.join(p)
  local s = M.players[p]
  local dt = input.dt or 0
  assert(dt >= 0 and dt < math.huge, "invalid command dt")
  -- time is the frame stamp; dt advances multiple commands sharing that stamp.
  local stamp = input.time or s.clock
  assert(stamp == stamp and math.abs(stamp) < math.huge, "invalid command time")
  s.clock = math.max(s.clock + dt, stamp)
  local now = s.clock
  advance(p, s, now)
  local chosen = select_slot(s, input.impulse or 0)
  if chosen and chosen ~= s.selected then
    s.pending = chosen
    if s.phase == "idle" then enter(p, s, "holster", now) end
  elseif chosen == s.selected and s.phase ~= "holster" then s.pending = nil end
  if s.phase ~= "idle" then return end
  if input.impulse == 20 and reload(p, s, now) then return end
  local d, a = M.definitions[s.selected], s.ammo[s.selected]
  if not (d.semi and input.attack_pressed or not d.semi and input.attack) then return end
  if d.magazine and a.clip == 0 then
    if now >= (s.click_at or 0) then
      engine.sound(p, 1, d.empty_sound, 1, 1); s.click_at = now + d.interval
    end
    reload(p, s, now); return
  end
  if d.magazine then a.clip = a.clip - 1 end
  local seq = "fire"
  if d.hit_delay then s.swing = 1 - s.swing; seq = s.swing == 1 and "swing1" or "swing2" end
  enter(p, s, "fire", now, seq)
  if d.hit_delay then s.hit_at = now + d.hit_delay else d.shoot(p, s, d) end
  publish(p, s)
end
function M.save_state()
  local out = {version = 2, slots = {}}
  for p, s in pairs(M.players) do
    local slot = engine.slot(p)
    if slot then
      local a, owned = {}, {}
      for k, v in pairs(s.ammo) do a[k] = {clip = v.clip, reserve = v.reserve} end
      for k, v in pairs(s.owned) do owned[k] = v end
      out.slots[slot] = {selected = s.selected, phase = s.phase, pending = s.pending,
        remaining = math.max(0, s.until_time - s.clock),
        hit_remaining = s.hit_at and math.max(0, s.hit_at - s.clock),
        click_remaining = math.max(0, (s.click_at or 0) - s.clock), ammo = a, owned = owned, swing = s.swing}
    end
  end
  return out
end
function M.load_state(data)
  M.reset()
  if not data then return end
  assert(data.version == 1 or data.version == 2, "unsupported weapons save version")
  for slot, v in pairs(data.slots or {}) do
    local p = engine.player(tonumber(slot))
    if p then
      assert(M.definitions[v.selected] and v.ammo[v.selected], "invalid weapon save")
      local now = engine.time()
      local s = {selected = v.selected, phase = v.phase, pending = v.pending,
        clock = now, until_time = now + v.remaining,
        hit_at = v.hit_remaining and now + v.hit_remaining,
        click_at = now + v.click_remaining, ammo = {}, owned = {}, swing = v.swing}
      for k, a in pairs(v.ammo) do s.ammo[k] = {clip = a.clip, reserve = a.reserve} end
      for k in pairs(s.ammo) do
        if data.version == 1 or (v.owned and v.owned[k]) then s.owned[k] = true end
      end
      M.players[p] = s
      engine.viewmodel(p, M.definitions[s.selected].model)
      local seq = s.phase == "fire" and M.definitions[s.selected].hit_delay
        and (s.swing == 1 and "swing1" or "swing2") or s.phase
      engine.viewanim(p, seq, true)
      publish(p, s)
    end
  end
end
return M
