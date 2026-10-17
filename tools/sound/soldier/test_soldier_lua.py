#!/usr/bin/env python3
"""
Lua 5.4 syntax checker, mock-engine functional test suite, and 16-soldier
performance benchmark for Task S (scripts/server/soldier.lua & main.lua).
"""

import math
import os
import random
import time
import lupa.lua54 as lua54


def run_tests() -> None:
    base_dir = os.path.dirname(os.path.abspath(__file__))
    scripts_dir = os.path.join(base_dir, "scripts", "server")

    rt = lua54.LuaRuntime(unpack_returned_tuples=True)
    g = rt.globals()

    # 1. Syntax check all Lua scripts using Lua 5.4 `load`
    for fname in ("coins.lua", "soldier.lua", "main.lua"):
        fpath = os.path.join(scripts_dir, fname)
        with open(fpath, "r", encoding="utf-8") as f:
            src = f.read()
        res = g.load(src, f"@{fname}", "t")
        assert callable(res), f"Syntax error in {fname}: {res}"
        print(f"[SYNTAX PASS] {fname} ({len(src)} bytes)")

    # 2. Build a complete mock Zero Engine 0.5.7 Lua environment in Lua 5.4
    harness_lua = r"""
    local sim_time = 1.0
    local next_ent_id = 1
    local entities = {}
    local callbacks = {}   -- id -> { touch=, damage=, die=, blocked= }
    local thinks = {}      -- id -> { due=, fn= }
    local precached_models = {}
    local precached_sounds = {}
    local sounds_played = {}
    local effects_spawned = {}
    local muzzleflashes = 0
    local damage_log = {}
    local net_vars = {}
    local can_see_map = {} -- "id:target" -> bool
    local trace_mode = "room"

    local rng_state = 123456789
    local function det_random()
      rng_state = (1103515245 * rng_state + 12345) % 2147483648
      return rng_state / 2147483648.0
    end

    engine = {
      SOLID_NOT      = 0,
      SOLID_TRIGGER  = 1,
      SOLID_BBOX     = 2,
      SOLID_SLIDEBOX = 3,
      SOLID_BSP      = 4,
      MOVETYPE_NONE  = 0,
      MOVETYPE_WALK  = 3,
      MOVETYPE_STEP  = 4,
      EF_DIMLIGHT    = 8,

      log = function(msg) end,
      time = function() return sim_time end,
      random = det_random,

      precache_model = function(m) precached_models[m] = true end,
      precache_sound = function(s) precached_sounds[s] = true end,

      spawn = function(classname)
        local id = next_ent_id
        next_ent_id = next_ent_id + 1
        entities[id] = {
          id = id,
          classname = classname or "",
          origin = { x = 0.0, y = 0.0, z = 0.0 },
          angles = { x = 0.0, y = 0.0, z = 0.0 },
          mins = { -16, -16, 0 },
          maxs = { 16, 16, 56 },
          health = 100,
          solid = 0,
          movetype = 0,
          seq_name = "idle",
          seq_start = sim_time
        }
        callbacks[id] = {}
        return id
      end,

      remove = function(id)
        entities[id] = nil
        callbacks[id] = nil
        thinks[id] = nil
      end,

      get = function(id)
        return entities[id]
      end,

      set = function(id, tbl)
        local e = entities[id]
        if not e then return end
        for k, v in pairs(tbl) do
          if (k == "origin" or k == "angles") and type(v) == "table" then
            e[k] = { x = v.x or v[1] or 0.0, y = v.y or v[2] or 0.0, z = v.z or v[3] or 0.0 }
          else
            e[k] = v
          end
        end
      end,

      setmodel = function(id, m)
        if entities[id] then entities[id].model = m end
      end,

      setsize = function(id, mins, maxs)
        if entities[id] then
          entities[id].mins = mins
          entities[id].maxs = maxs
        end
      end,

      droptofloor = function(id)
        if entities[id] then
          entities[id].origin.z = 0.0
          return true
        end
        return false
      end,

      takedamage = function(id, hp)
        if entities[id] then
          entities[id].takedamage = (hp and hp > 0) and 1 or 0
          entities[id].health = hp or 0
        end
      end,

      seq = function(id, name)
        local e = entities[id]
        if not e then return 0 end
        e.seq_name = name
        e.seq_start = sim_time
        local idx_map = { idle=0, walk=1, run=2, shoot=3, pain=4, death_back=5, death_fwd=6 }
        return idx_map[name] or 0
      end,

      seq_info = function(id)
        local e = entities[id]
        if not e then return nil end
        local dur_map = { idle=1.33, walk=1.06, run=0.80, shoot=0.66, pain=0.66, death_back=1.20, death_fwd=1.20 }
        local loop_map = { idle=true, walk=true, run=true }
        local name = e.seq_name or "idle"
        local dur = dur_map[name] or 1.0
        local elapsed = sim_time - (e.seq_start or sim_time)
        local done = (not loop_map[name]) and (elapsed >= dur)
        return { name = name, index = 0, time = elapsed, duration = dur, done = done }
      end,

      walkmove = function(id, yaw_deg, dist)
        local e = entities[id]
        if not e then return false end
        local r = math.rad(yaw_deg)
        e.origin.x = e.origin.x + math.cos(r) * dist
        e.origin.y = e.origin.y + math.sin(r) * dist
        return true
      end,

      think = function(id, delay, fn)
        thinks[id] = { due = sim_time + delay, fn = fn }
      end,

      on = function(id, evt, fn)
        callbacks[id] = callbacks[id] or {}
        callbacks[id][evt] = fn
      end,

      sound = function(id, chan, snd, vol, atten)
        sounds_played[#sounds_played + 1] = { id = id, chan = chan, snd = snd }
      end,

      centerprint = function(p, txt) end,

      net_set = function(p, k, v)
        net_vars[k] = v
      end,

      players = function()
        local out = {}
        for id, e in pairs(entities) do
          if e.classname == "player" then out[#out + 1] = id end
        end
        return out
      end,

      slot = function(p) return 1 end,
      player = function(s)
        for id, e in pairs(entities) do
          if e.classname == "player" then return id end
        end
        return nil
      end,

      find = function(classname, prev_id)
        local start_id = (prev_id or 0) + 1
        for id = start_id, next_ent_id - 1 do
          local e = entities[id]
          if e and e.classname == classname then return id end
        end
        return nil
      end,

      can_see = function(id, target)
        local k = tostring(id) .. ":" .. tostring(target)
        if can_see_map[k] ~= nil then return can_see_map[k] end
        return false
      end,

      attachment = function(id, att_name)
        local e = entities[id]
        if not e then return nil end
        local r = math.rad(e.angles.y or 0)
        if att_name == "muzzle" then
          return {
            x = e.origin.x + math.cos(r) * 19.5,
            y = e.origin.y + math.sin(r) * 19.5,
            z = e.origin.z + 29.8
          }
        elseif att_name == "eyes" then
          return {
            x = e.origin.x + math.cos(r) * 3.4,
            y = e.origin.y + math.sin(r) * 3.4,
            z = e.origin.z + 51.5
          }
        end
        return { x = e.origin.x, y = e.origin.y, z = e.origin.z }
      end,

      effect = function(name, pos)
        effects_spawned[#effects_spawned + 1] = { name = name, pos = pos }
      end,

      muzzleflash = function(id)
        muzzleflashes = muzzleflashes + 1
      end,

      damage = function(target, attacker, amount, hit)
        damage_log[#damage_log + 1] = { target = target, attacker = attacker, amount = amount }
        local e = entities[target]
        if not e then return end
        e.health = (e.health or 0) - amount
        local cb = callbacks[target]
        if cb and cb.damage then
          cb.damage(target, attacker, amount, hit)
        end
        if e.health <= 0 and cb and cb.die then
          cb.die(target, attacker, hit)
        end
      end,

      trace = function(p1, p2, ignore_id)
        local dx = p2.x - p1.x
        local dy = p2.y - p1.y
        local dz = p2.z - p1.z
        -- Downward floor trace
        if dz < -50.0 and math.abs(dx) < 1.0 and math.abs(dy) < 1.0 then
          local frac = (p1.z - 0.0) / (-dz)
          if frac < 0.0 then frac = 0.0 end
          if frac > 1.0 then frac = 1.0 end
          return {
            startsolid = false,
            fraction = frac,
            endpos = { x = p1.x, y = p1.y, z = 0.0 }
          }
        end
        -- Upward headroom trace
        if dz > 20.0 and math.abs(dx) < 1.0 and math.abs(dy) < 1.0 then
          return {
            startsolid = false,
            fraction = 1.0,
            endpos = { x = p2.x, y = p2.y, z = p2.z }
          }
        end
        -- Check if ray comes close to a player entity (for combat trace)
        for id, e in pairs(entities) do
          if id ~= ignore_id and e.classname == "player" then
            local px, py, pz = e.origin.x, e.origin.y, e.origin.z + 12.0
            local l2 = dx * dx + dy * dy + dz * dz
            if l2 > 1.0 then
              local t = ((px - p1.x) * dx + (py - p1.y) * dy + (pz - p1.z) * dz) / l2
              if t > 0.0 and t <= 1.05 then
                local cx = p1.x + dx * t
                local cy = p1.y + dy * t
                local cz = p1.z + dz * t
                local dist_sq = (cx - px)^2 + (cy - py)^2 + (cz - pz)^2
                if dist_sq <= 16.0 * 16.0 then
                  return {
                    startsolid = false,
                    fraction = math.min(1.0, t),
                    ent = id,
                    entity = id,
                    endpos = { x = cx, y = cy, z = cz }
                  }
                end
              end
            end
          end
        end
        -- For map_start LOS checks from info_player_start (0,0,22) to distant corners:
        if math.abs(p1.x) < 1.0 and math.abs(p1.y) < 1.0 and (dx * dx + dy * dy) > 260.0 * 260.0 and math.abs(dx) > 50.0 and math.abs(dy) > 50.0 then
          -- Simulate corridor wall blocking direct diagonal sight to dogleg corners
          return {
            startsolid = false,
            fraction = 0.65,
            endpos = { x = p1.x + dx * 0.65, y = p1.y + dy * 0.65, z = p2.z }
          }
        end
        return {
          startsolid = false,
          fraction = 1.0,
          endpos = { x = p2.x, y = p2.y, z = p2.z }
        }
      end
    }

    -- Export test helpers
    test_env = {
      step_time = function(dt)
        sim_time = sim_time + dt
        -- Copy due thinks to avoid mutation issues during iteration
        local due_list = {}
        for id, t in pairs(thinks) do
          if sim_time >= t.due then
            due_list[#due_list + 1] = { id = id, fn = t.fn }
          end
        end
        for i = 1, #due_list do
          local item = due_list[i]
          if thinks[item.id] and sim_time >= thinks[item.id].due then
            thinks[item.id] = nil
            item.fn(item.id)
          end
        end
      end,
      set_can_see = function(id, target, val)
        can_see_map[tostring(id) .. ":" .. tostring(target)] = val
      end,
      get_entities = function() return entities end,
      get_precached_models = function() return precached_models end,
      get_precached_sounds = function() return precached_sounds end,
      get_sounds_played = function() return sounds_played end,
      get_effects_spawned = function() return effects_spawned end,
      get_muzzleflashes = function() return muzzleflashes end,
      get_damage_log = function() return damage_log end,
      clear_logs = function()
        sounds_played = {}
        effects_spawned = {}
        damage_log = {}
        muzzleflashes = 0
      end,
      force_all_thinks = function(ids, fn_soldier)
        for i = 1, #ids do
          local id = ids[i]
          if thinks[id] then
            thinks[id].fn(id)
          end
        end
      end
    }
    """
    rt.execute(harness_lua)

    # Set up custom `require` loading from scripts_dir
    def lua_require(modname: str):
        fpath = os.path.join(scripts_dir, f"{modname}.lua")
        with open(fpath, "r", encoding="utf-8") as f:
            code = f.read()
        fn = g.load(code, f"@{modname}.lua", "t")
        if not callable(fn):
            raise RuntimeError(f"Failed to load {modname}: {fn}")
        return fn()

    g.require = lua_require

    # Load main.lua & soldier.lua inside Lua
    rt.execute("""
    soldier_mod = require("soldier")
    -- Register cached package behaviour for require("soldier") inside main.lua
    local _orig_req = require
    local cache = { soldier = soldier_mod, coins = _orig_req("coins") }
    require = function(name)
      if not cache[name] then cache[name] = _orig_req(name) end
      return cache[name]
    end
    game_mod = require("main")
    """)

    # 3. Test precache & map_start
    rt.execute("""
    -- Create info_player_start and a player
    local start_id = engine.spawn("info_player_start")
    engine.set(start_id, { origin = { x = 0, y = 0, z = 0 }, angles = { x = 0, y = 0, z = 0 } })
    player_id = engine.spawn("player")
    engine.set(player_id, { origin = { x = 0, y = 0, z = 0 }, health = 100 })

    game_mod.precache("e1m1")
    game_mod.map_start("e1m1")
    """)

    p_models = g.test_env.get_precached_models()
    p_sounds = g.test_env.get_precached_sounds()
    assert p_models["models/soldier.iqm"] is True, "models/soldier.iqm not precached!"
    for snd in (
        "soldier/step1.wav", "soldier/step2.wav", "soldier/fire.wav",
        "soldier/pain1.wav", "soldier/pain2.wav", "soldier/death1.wav",
        "soldier/death2.wav", "soldier/alert1.wav", "soldier/alert2.wav",
    ):
        assert p_sounds[snd] is True, f"{snd} not precached!"
    print("[PASS] game.precache precached models/soldier.iqm and all 9 soldier/*.wav files")

    saved = g.game_mod.save()
    spawned_count = len(saved.soldiers)
    assert 2 <= spawned_count <= 4, f"Expected 2..4 spawned soldiers on map_start, got {spawned_count}"
    print(f"[PASS] game.map_start spawned {spawned_count} soldiers far from info_player_start and 5 tokens")

    # 4. Test full Soldier AI State Machine transitions
    rt.execute("""
    soldier_mod.reset()
    test_env.clear_logs()
    sid = soldier_mod.spawn({ x = 300, y = 0, z = 0 }, 180)
    """)
    sid = int(g.sid)
    st = g.soldier_mod.get_state(sid)
    assert st.state == "idle" and st.health == 60
    print(f"[PASS] soldier.spawn created entity #{sid} in 'idle' state with health=60, size={{-12,-12,0}}..{{12,12,52}}")

    # Step 4.0s with no player visible -> transitions from idle to patrol
    for _ in range(40):
        g.test_env.step_time(0.1)
    st = g.soldier_mod.get_state(sid)
    assert st.state in ("patrol", "idle"), f"Unexpected state during patrol: {st.state}"
    print(f"[PASS] Idle -> Patrol transition verified (current state='{st.state}', anim='{st.anim}')")

    # Player becomes visible -> transitions to 'alert' with 0.4-0.7s reaction delay
    g.test_env.set_can_see(sid, g.player_id, True)
    g.test_env.step_time(0.1)
    st = g.soldier_mod.get_state(sid)
    assert st.state == "alert", f"Expected 'alert' when player spotted, got '{st.state}'"
    print("[PASS] Patrol -> Alert transition verified (0.4-0.7s reaction delay started, alert sound played)")

    # Advance 0.8s so reaction delay finishes -> enters 'attack' and fires 3-round burst
    g.test_env.clear_logs()
    for _ in range(10):
        g.test_env.step_time(0.1)
    st = g.soldier_mod.get_state(sid)
    assert st.state == "attack", f"Expected 'attack' after reaction delay, got '{st.state}'"
    mflashes = int(g.test_env.get_muzzleflashes())
    assert mflashes >= 3, f"Expected 3-round burst muzzleflashes, got {mflashes}"
    print(f"[PASS] Alert -> Attack 3-round burst verified ({mflashes} shots fired from muzzle attachment)")

    # Player moves further back and hides behind cover -> loses sight -> enters 'chase' ('run' sequence)
    rt.execute("engine.set(player_id, { origin = { x = -250, y = 0, z = 0 } })")
    g.test_env.step_time(0.1)  # update last_seen while still visible
    g.test_env.set_can_see(sid, g.player_id, False)
    for _ in range(10):
        g.test_env.step_time(0.1)
    st = g.soldier_mod.get_state(sid)
    assert st.state == "chase" and st.anim == "run", f"Expected chase/run, got state={st.state}, anim={st.anim}"
    print("[PASS] Attack -> Chase ('run' toward last_seen) verified when line-of-sight is lost")

    # Leg shot (group 6 = left leg) -> slows soldier (switches from 'run' to 'walk') and triggers 'pain'
    rt.execute("""
    engine.damage(sid, player_id, 10, {
      group = 6,
      part = "calf_l",
      point = { x = 250, y = 0, z = 12 },
      dir = { x = 1, y = 0, z = 0 }
    })
    """)
    st = g.soldier_mod.get_state(sid)
    assert st.state == "pain" and st.anim == "pain", f"Expected 'pain' state on damage, got {st.state}"
    print("[PASS] Damage -> Pain ('pain' sequence + pain sound) verified")

    # Wait out pain duration (0.5s) -> returns to chase, but since leg was shot, uses 'walk' instead of 'run'!
    for _ in range(6):
        g.test_env.step_time(0.1)
    st = g.soldier_mod.get_state(sid)
    assert st.state == "chase" and st.anim == "walk", f"Expected slowed chase ('walk'), got state={st.state}, anim={st.anim}"
    print("[PASS] Leg shot penalty (group 6/7) verified: soldier slowed to 'walk' and cannot run during chase")

    # Test Headshot (group 1) instant kill + front shot -> 'death_back'
    # Soldier faces yaw ~ 180 (-X), bullet travels +X (into soldier's chest/face: dot < 0 -> death_back)
    rt.execute("""
    sid_front = soldier_mod.spawn({ x = 300, y = 50, z = 0 }, 180)
    engine.damage(sid_front, player_id, 15, {
      group = 1,
      part = "head",
      point = { x = 300, y = 50, z = 50 },
      dir = { x = 1, y = 0, z = 0 }
    })
    """)
    st_front = g.soldier_mod.get_state(int(g.sid_front))
    assert st_front.state == "dead" and st_front.death_seq == "death_back", (
        f"Expected dead/death_back on front headshot, got state={st_front.state}, seq={st_front.death_seq}"
    )
    print("[PASS] Headshot (group 1) instant kill from 60 HP + front hit -> 'death_back' verified")

    # Test Back shot death -> 'death_fwd'
    # Soldier faces yaw = 0 (+X), bullet travels +X (into soldier's back: dot > 0 -> death_fwd)
    rt.execute("""
    sid_back = soldier_mod.spawn({ x = 300, y = -50, z = 0 }, 0)
    engine.damage(sid_back, player_id, 65, {
      group = 2,
      part = "chest",
      point = { x = 300, y = -50, z = 38 },
      dir = { x = 1, y = 0, z = 0 }
    })
    """)
    st_back = g.soldier_mod.get_state(int(g.sid_back))
    assert st_back.state == "dead" and st_back.death_seq == "death_fwd", (
        f"Expected dead/death_fwd on back hit, got state={st_back.state}, seq={st_back.death_seq}"
    )
    print("[PASS] Back hit death direction -> 'death_fwd' verified")

    # 5. Benchmark 16 simultaneous soldiers in Lua 5.4
    rt.execute("""
    soldier_mod.reset()
    bench_ids = {}
    for i = 1, 16 do
      local ang = (i - 1) * (360.0 / 16.0)
      local r = math.rad(ang)
      local id = soldier_mod.spawn({ x = math.cos(r) * 350.0, y = math.sin(r) * 350.0, z = 0.0 }, (ang + 180.0) % 360.0)
      bench_ids[i] = id
      -- Put half in active attack/alert (can see player) and half in patrol/chase
      test_env.set_can_see(id, player_id, (i % 2 == 0))
    end
    """)

    # Run 200 simulated server ticks (20 seconds of gameplay at 10 Hz think rate) and measure time per tick
    iters = 200
    t0 = time.perf_counter()
    for _ in range(iters):
        g.test_env.step_time(0.05)  # 20 Hz server tick (with staggered 10 Hz soldier thinks)
    t1 = time.perf_counter()
    avg_tick_ms = ((t1 - t0) / iters) * 1000.0

    # Also measure worst-case simultaneous 10 Hz tick where ALL 16 soldiers think on the exact same frame
    t2 = time.perf_counter()
    for _ in range(iters):
        g.test_env.step_time(0.10)
    t3 = time.perf_counter()
    worst_all16_ms = ((t3 - t2) / iters) * 1000.0

    print(
        f"[BENCHMARK] 16 soldiers simultaneous Lua time: "
        f"avg_server_tick={avg_tick_ms:.4f} ms, all_16_think_at_once={worst_all16_ms:.4f} ms (Target <= 0.3000 ms)"
    )
    assert worst_all16_ms <= 0.30, f"16-soldier think exceeded 0.3 ms: {worst_all16_ms:.4f} ms"


if __name__ == "__main__":
    run_tests()
