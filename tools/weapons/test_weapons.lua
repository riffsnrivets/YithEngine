assert(_VERSION == "Lua 5.4")
assert(not io and not os and not debug and not load and not package)
local checks, shots, strikes, now, anims, net, durations = 0, {}, {}, 0, {}, {}, {}
local function eq(a,b,label)
  checks = checks + 1
  assert(a == b, (label or "check") .. ": got " .. tostring(a) .. " expected " .. tostring(b))
end
local events = {}
engine = {
  time = function() return now end,
  slot = function(p) return p % 100 end,
  player = function(slot) return 100 + slot end,
  precache_model = function() end, precache_sound = function() end,
  claim_weapons = function(v) eq(v,true,"claim") end,
  net_set = function(p,k,v) net[p] = net[p] or {}; net[p][k] = v end,
  viewmodel = function(p,m) events[#events+1] = "model:"..m end,
  viewanim = function(p,n,restart)
    eq(restart,true,"animation restart"); anims[p] = n; events[#events+1] = n
  end,
  viewanim_info = function(p) return {name=anims[p],duration=durations[anims[p]] or 0} end,
  view_kick = function(p,k) eq(k,2,"kick") end,
  sound = function() events[#events+1] = "click" end,
  fire_bullets = function(p,o)
    eq(o.count,1); eq(o.range,4096); eq(o.damage,18)
    eq(o.spread.x,.01); eq(o.spread.y,.01)
    eq(o.on_hit({group=1}),45,"head"); eq(o.on_hit({part="head"}),45)
    eq(o.on_hit({group=2,part="chest"}),18)
    shots[#shots+1] = p
    return {}
  end,
  melee = function(p,r,d) eq(r,64); eq(d,20); strikes[#strikes+1] = p end
}
local W = require("weapons")
local function reset()
  W.reset(); shots={}; strikes={}; events={}; now=0; durations={}; net={}
  W.join(101)
end
local function input(dt,attack,pressed,impulse,stamp,p)
  W.player_input(p or 101,{dt=dt,time=stamp or 0,attack=attack or false,
    attack_pressed=pressed or false,impulse=impulse or 0})
end
local function phase(v) eq(W.players[101].phase,v,"phase") end
W.precache()
reset(); phase("draw"); input(.35); phase("idle")
input(0,true,true); eq(#shots,1); phase("fire")
for i=1,100 do input(.01,true,false) end
eq(#shots,1,"held semi automatic"); phase("idle")
input(0,true,true); eq(#shots,2)
input(.01,true,true); eq(#shots,2,"cooldown press discarded")
input(.24,false,false); phase("idle")
input(0,true,true); eq(#shots,3)
-- Empty magazine automatically enters reload and conserves total ammo.
for i=4,12 do input(.25,true,true) end
eq(#shots,12); eq(net[101].ammo_clip,0)
input(.25); phase("reload"); eq(net[101].ammo_reserve,48)
input(1.599); phase("reload"); input(.001); phase("idle")
eq(net[101].ammo_clip,12); eq(net[101].ammo_reserve,36)
-- Manual partial reload uses animation duration when available.
input(0,true,true); input(.25); durations.reload=.7
input(0,false,false,20); phase("reload"); input(.699); phase("reload")
input(.001); phase("idle"); eq(net[101].ammo_reserve,35)
-- Switch must finish firing before holster, then draw next model.
reset(); input(.35); input(0,true,true); input(.1,false,false,1)
phase("fire"); input(.15); phase("holster")
eq(W.players[101].selected,2); input(.25); phase("draw")
eq(W.players[101].selected,1); input(.3); phase("idle")
local joined=table.concat(events,"|")
assert(joined:find("fire|holster|model:models/v_axe.iqm|draw",1,true))
input(0,true,true); eq(anims[101],"swing1"); eq(#strikes,0)
input(.199); eq(#strikes,0); input(.001); eq(#strikes,1)
input(.3,true,false); eq(anims[101],"swing2"); eq(#strikes,1)
input(.2); eq(#strikes,2); input(.3); phase("idle")
-- Selection slots, cycling both ways, unsupported slots ignored.
input(0,false,false,9); phase("idle")
input(0,false,false,10); phase("holster"); input(.6); eq(W.players[101].selected,2)
input(0,false,false,12); input(.55); eq(W.players[101].selected,1)
-- Pending switch replacement before holster and selecting current cancels it.
reset(); input(.1,false,false,1); input(.01,false,false,2)
input(.24); phase("idle"); eq(W.players[101].selected,2)
-- Exhaust reserve; click throttles and no negative clip.
W.players[101].ammo[2]={clip=1,reserve=0}
input(0,true,true); input(.25); phase("idle")
input(0,true,true); input(.01,true,true)
eq(#shots,1); eq(net[101].ammo_clip,0)
local clicks=0; for _,v in ipairs(events) do if v=="click" then clicks=clicks+1 end end
eq(clicks,1)
-- Save/load pending melee hit across changed entity IDs and absolute clock.
reset(); input(.35,false,false,1); input(.55); input(0,true,true); input(.1)
local saved=W.save_state(); now=100
W.load_state(saved); eq(#strikes,0); input(.099,false,false,0,100)
eq(#strikes,0); input(.001,false,false,0,100); eq(#strikes,1)
local after=W.save_state(); W.load_state(after); input(.5,false,false,0,100)
eq(#strikes,1,"consumed hit does not repeat")
eq(saved.slots[1].hit_remaining > 0,true,"save is detached")
-- Reload saves cannot duplicate ammo and restore their remaining deadline.
reset(); input(.35); input(0,true,true); input(.25,false,false,20); input(.5)
local reloadsave=W.save_state(); now=1000; W.load_state(reloadsave)
input(1.099,false,false,0,1000); phase("reload")
input(.001,false,false,0,1000); phase("idle")
eq(net[101].ammo_clip,12); eq(net[101].ammo_reserve,47)
input(5,false,false,0,1000); eq(net[101].ammo_reserve,47)
-- Selecting during reload queues a holster after the ammo transfer.
reset(); input(.35); input(0,true,true); input(.25,false,false,20)
input(.1,false,false,1); phase("reload"); input(1.5); phase("holster")
input(.25); phase("draw"); eq(W.players[101].selected,1)
-- Save during draw preserves the selected destination.
local switching=W.save_state(); now=50; W.load_state(switching)
input(.3,false,false,0,50); phase("idle"); eq(W.players[101].selected,1)
reset(); input(.35,false,false,1); input(.1)
local holstersave=W.save_state(); now=80; W.load_state(holstersave)
input(.149,false,false,0,80); phase("holster")
input(.001,false,false,0,80); phase("draw"); eq(W.players[101].selected,1)
-- Loading a pistol fire animation never produces a second shot.
reset(); input(.35); input(0,true,true)
local firesave=W.save_state(); now=90; W.load_state(firesave)
input(.25,false,false,0,90); eq(#shots,1); eq(net[101].ammo_clip,11)
-- Many 8/10/14 ms commands share one frame stamp: seconds determine shots.
for _,dt in ipairs({.008,.010,.014}) do
  reset(); input(.35)
  local elapsed,last,expected=0,-10,0
  for i=1,1000 do
    local press=i%2==1
    elapsed=elapsed+dt
    local s=W.players[101]
    -- Independent expected schedule, high reserve removes reload from this test.
    s.ammo[2].clip=10000
    if press and elapsed-last+1e-9 >= .25 then expected=expected+1; last=elapsed end
    input(dt,press,press,0,0)
  end
  eq(#shots,expected,"same frame short commands "..dt)
end
-- Distinct timestamps must not count dt twice; backwards stamps cannot rewind.
reset(); input(.35,false,false,0,.35)
for i=1,100 do input(.01,false,false,0,.35+i*.01) end
eq(math.abs(W.players[101].clock-1.35)<1e-8,true)
input(0,false,false,0,-100); eq(math.abs(W.players[101].clock-1.35)<1e-8,true)
-- Per-player isolation and save entity remapping.
W.join(102); input(.35,false,false,0,0,102); input(0,true,true,0,0,102)
eq(net[102].ammo_clip,11); eq(net[101].ammo_clip,12)
W.leave(102); eq(W.players[102],nil)
-- Main module retains original game hooks/classes and persists both systems.
local game=require("main")
for _,key in ipairs({"precache","map_start","player_join","player_leave","save","load","player_input"}) do
  eq(type(game[key]),"function","game hook "..key)
end
eq(type(game.classes.lua_token),"function")
eq(type(game.classes.monster_soldier_lua),"function")
game.player_join(103); eq(net[103].tokens,0); eq(net[103].ammo_clip,12)
local state=game.save(); eq(state.weapons.version,1); eq(type(state.soldiers),"table")
game.player_leave(103); eq(W.players[103],nil)
-- Slot mapping survives an actual entity-id change on load.
local remap=W.save_state()
engine.player=function(slot) return 200+slot end
W.load_state(remap)
eq(W.players[101],nil); eq(type(W.players[201]),"table")
eq(W.players[201].ammo[2].clip,12)
-- Save data is plain and has no function/userdata/thread or table cycles.
local function plain(t,seen)
  if type(t)~="table" then
    eq(type(t)=="number" or type(t)=="string" or type(t)=="boolean" or t==nil,true)
    return
  end
  seen=seen or {}; assert(not seen[t]); seen[t]=true
  for k,v in pairs(t) do plain(k,seen); plain(v,seen) end
  seen[t]=nil
end
plain(remap)
-- Ammo HUD must still draw when there are no tokens, and show token HUD too.
local texts={}
engine.net=function(k) return ({ammo_clip="7",ammo_reserve="36",tokens_total="0"})[k] end
engine.fill=function() end
engine.text=function(x,y,t) texts[#texts+1]={x=x,y=y,t=t} end
TEST_CLIENT.draw(640,480,0); eq(#texts,1); eq(texts[1].t,"7 / 36"); eq(texts[1].y,440)
engine.net=function(k) return ({ammo_clip="7",ammo_reserve="36",tokens_total="5",tokens="2"})[k] end
texts={}; TEST_CLIENT.draw(640,480,0); eq(#texts,2); eq(texts[2].t,"TOKENS 2/5")
print(("PASS: %d assertions, Lua 5.4 sandbox; FSM/ammo/switch/save/command timing"):format(checks))
