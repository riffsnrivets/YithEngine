assert(_VERSION=="Lua 5.4" and not io and not os and not debug and not load and not package)
local checks,now,dm,nextid=0,0,0,1000
local entities,handlers,timers,owned,nets,notifications,models={},{},{},{},{},{},{}
local slots={[101]=1,[102]=2}
local sounds=0
local function eq(a,b,msg)
  checks=checks+1
  assert(a==b,(msg or "check")..": got "..tostring(a).." expected "..tostring(b))
end
local function copy(v)
  if type(v)~="table" then return v end
  local out={}; for k,n in pairs(v) do out[k]=copy(n) end; return out
end
local function live(id) assert(entities[id],"dead entity"); return entities[id] end
local function mine(id) assert(owned[id],"write to QC-owned entity"); return live(id) end
engine={SOLID_NOT=0,SOLID_TRIGGER=1,MOVETYPE_NONE=0,
  time=function() return now end,
  cvar=function(k) eq(k,"deathmatch"); return dm end,
  slot=function(id) return slots[id] end,
  player=function(slot) for id,s in pairs(slots) do if s==slot then return id end end end,
  get=function(id) return copy(entities[id]) end,
  set=function(id,fields) local e=mine(id); for k,v in pairs(fields) do e[k]=copy(v) end end,
  setmodel=function(id,path)
    eq(models[path] or path=="",true,"model precached")
    mine(id).model=path
  end,
  setsize=function(id,a,b) local e=mine(id); e.mins=copy(a); e.maxs=copy(b) end,
  spawn=function(class)
    nextid=nextid+1; entities[nextid]={classname=class,origin={x=0,y=0,z=0},angles={y=0}}
    owned[nextid]=true; return nextid
  end,
  remove=function(id) mine(id); entities[id]=nil; timers[id]=nil; handlers[id]=nil; owned[id]=nil end,
  on=function(id,event,fn) mine(id); eq(event,"touch"); handlers[id]=fn end,
  think=function(id,dt,fn) mine(id); assert(dt>0); timers[id]={at=now+dt,fn=fn} end,
  precache_model=function(path) models[path]=true end,
  precache_sound=function(path) eq(path,"weapons/pkup.wav") end,
  sound=function(p,ch,path,vol,atten)
    eq(slots[p]~=nil,true); eq(path,"weapons/pkup.wav"); sounds=sounds+1
  end,
  net_set=function(p,k,v)
    nets[p]=nets[p] or {}
    if nets[p][k]==v then return end -- actual 0.6.3 dedup semantics
    nets[p][k]=v
    if k=="pickup" then notifications[#notifications+1]={player=p,value=v} end
  end,
  claim_weapons=function(on) eq(on,true,"loaded games keep the weapons in Lua") end,
  centerprint=function() error("pickup must not centerprint") end,
  viewmodel=function() end,viewanim=function() end,viewanim_info=function() return nil end
}
local W=require("weapons")
local P=require("pickups")
local function player(id)
  entities[id]={classname="player",health=100,origin={x=0,y=0,z=0}}
  W.join(id)
end
local function reset(mode)
  P.clear(); W.reset()
  now=0; dm=mode or 0; entities={}; owned={}; handlers={}; timers={}; nets={}
  notifications={}; sounds=0; slots={[101]=1,[102]=2}; models={}
  P.install({},{}); P.precache(); player(101); player(102)
end
local function advance(dt)
  local target=now+dt
  while true do
    local id,best
    for n,t in pairs(timers) do
      if t.at<=target+1e-9 and (not best or t.at<best.at or t.at==best.at and n<id) then id,best=n,t end
    end
    if not id then break end
    now=best.at; timers[id]=nil; best.fn(id)
  end
  now=target
end
local function spawn(class)
  return P.spawn(class,{x=10,y=20,z=30})
end
local function touch(id,p)
  if handlers[id] then handlers[id](id,p or 101) end
end
local function count()
  local n=0; for _ in pairs(P.items) do n=n+1 end; return n
end
reset()
eq(W.has(101,1),true); eq(W.has(101,2),true)
eq(W.players[101].ammo[2].clip,12); eq(W.players[101].ammo[2].reserve,24)
local a=spawn("ammo_pistol"); touch(a)
eq(W.players[101].ammo[2].reserve,36); eq(entities[a],nil); eq(count(),0)
eq(nets[101].pickup,"Pistol ammo +12"); eq(sounds,1)
local b=spawn("ammo_pistol_big"); touch(b)
eq(W.players[101].ammo[2].reserve,72)
b=spawn("ammo_pistol_big"); touch(b)
eq(W.players[101].ammo[2].reserve,96); eq(nets[101].pickup,"Pistol ammo +24")
b=spawn("ammo_pistol"); touch(b)
eq(entities[b]~=nil,true,"full ammo leaves pickup"); eq(count(),1); eq(sounds,3)
eq(W.give_ammo(101,2,12),0); eq(W.give_ammo(101,1,12),0)
-- Duplicate weapons supply reserve only, never refill a partial clip.
reset(); W.players[101].ammo[2].clip=3
a=spawn("weapon_pistol"); touch(a)
eq(W.players[101].ammo[2].clip,3); eq(W.players[101].ammo[2].reserve,36)
W.give_ammo(101,2,1000); a=spawn("weapon_pistol"); touch(a)
eq(entities[a]~=nil,true); eq(W.players[101].ammo[2].reserve,96)
a=spawn("weapon_axe"); touch(a); eq(entities[a]~=nil,true,"duplicate axe without ammo stays")
-- A missing weapon is acquired even with full reserve; no forced auto-selection.
W.players[101].owned[2]=nil; W.players[101].ammo[2].clip=0
touch(a,102) -- player 2 already owns axe too
local g=spawn("weapon_pistol"); touch(g)
eq(W.has(101,2),true); eq(W.players[101].ammo[2].clip,12)
eq(W.players[101].ammo[2].reserve,96); eq(entities[g],nil)
-- Ammo can be stocked before a weapon is owned; selection/cycling skips it.
W.players[101].owned[2]=nil; W.players[101].selected=1; W.players[101].phase="idle"
W.player_input(101,{dt=0,time=now,impulse=2}); eq(W.players[101].selected,1); eq(W.players[101].pending,nil)
W.player_input(101,{dt=0,time=now,impulse=10}); eq(W.players[101].pending,nil)
W.player_input(101,{dt=0,time=now,impulse=12}); eq(W.players[101].pending,nil)
W.players[101].ammo[2].reserve=0; eq(W.give_ammo(101,2,12),12); eq(W.has(101,2),false)
local acquired,amount=W.give_weapon(101,2); eq(acquired,true); eq(W.has(101,2),true)
eq(W.players[101].ammo[2].reserve,12)
-- Reject dead players, non-players, missing IDs, and non-client impostors.
reset(); a=spawn("ammo_pistol"); entities[101].health=0; touch(a)
eq(entities[a]~=nil,true); eq(sounds,0)
entities[101].health=-10; touch(a); eq(sounds,0)
entities[999]={classname="monster_soldier_lua",health=60}; touch(a,999); eq(sounds,0)
entities[999].classname="player"; touch(a,999); eq(sounds,0)
touch(a,888); eq(sounds,0)
entities[101].health=100; touch(a); eq(sounds,1)
-- Aliases register before parse and all stock gun/ammo classes resolve.
reset(); local classes={untouched=function() end}; P.install(classes)
for alias,kind in pairs(P.aliases) do
  eq(type(classes[alias]),"function",alias)
  local id=engine.spawn(alias); classes[alias](id)
end
eq(count(),0,"class callbacks defer until map_start")
P.map_start(); eq(count(),11)
for id,v in pairs(P.items) do
  eq(v.kind,P.aliases[entities[id].classname])
end
P.install(classes,{legacy=false})
for alias in pairs(P.aliases) do eq(classes[alias],nil) end
eq(type(classes.weapon_pistol),"function"); eq(type(classes.untouched),"function")
eq(P.spawn("item_shells",{x=0,y=0,z=0}),nil)
-- zero_test1's four specific entities are covered without changing the map.
P.clear(); P.install(classes)
for _,alias in ipairs({"weapon_supershotgun","weapon_nailgun","item_shells","item_spikes"}) do
  local id=engine.spawn(alias); classes[alias](id)
end
P.map_start(); eq(count(),4)
-- Bob is absolute around base, not accumulated drift; deterministic rotation.
local id=next(P.items); local base=copy(P.items[id].base)
advance(2)
eq(math.abs(entities[id].origin.z-base.z)<=2.000001,true)
eq(entities[id].origin.x,base.x); eq(entities[id].origin.y,base.y)
eq(math.abs(entities[id].angles.y-180)<1e-6,true)
-- DM hides trigger+model, rejects stale/repeated touches, restores at exact deadlines.
reset(1); a=spawn("ammo_pistol"); local stale=handlers[a]; touch(a)
eq(entities[a].model,""); eq(entities[a].solid,engine.SOLID_NOT)
stale(a,101); stale(a,102); eq(sounds,1); eq(W.players[102].ammo[2].reserve,24)
advance(19.999); eq(P.items[a].active,false)
advance(.001); eq(P.items[a].active,true); eq(entities[a].solid,engine.SOLID_TRIGGER)
touch(a); eq(W.players[101].ammo[2].reserve,48); eq(sounds,2)
local nonempty=0; for _,v in ipairs(notifications) do if v.value~="" then nonempty=nonempty+1 end end
eq(nonempty,2,"identical pickup messages each send an event")
local gun=spawn("weapon_pistol"); touch(gun)
advance(29.999); eq(P.items[gun].active,false)
advance(.001); eq(P.items[gun].active,true)
-- Full reserve does not start a DM timer; another player can collect it.
W.give_ammo(101,2,1000); a=spawn("ammo_pistol"); touch(a)
eq(P.items[a].active,true); eq(P.items[a].respawn_at,nil)
touch(a,102); eq(P.items[a].active,false); eq(W.players[102].ammo[2].reserve,36)
-- SP save restores only remaining pickups, with new entity IDs, never consumed ones.
reset(); local eaten=spawn("ammo_pistol"); touch(eaten); local left=spawn("ammo_pistol_big")
local saved=P.save_state(); local inventory=W.save_state(); eq(#saved.items,1)
P.load_state(saved); eq(entities[left],nil); eq(count(),1); eq(entities[eaten],nil)
local replacement=next(P.items); eq(replacement~=left,true)
touch(replacement); eq(count(),0)
eq(#saved.items,1,"save detached from mutable world")
P.load_state({version=1,items={}}); eq(count(),0,"empty save never repopulates map")
-- DM saves remaining delay, both ammo and weapon, relative to new engine time.
reset(1); a=spawn("ammo_pistol"); gun=spawn("weapon_pistol"); touch(a); touch(gun)
advance(7); saved=P.save_state(); now=500
P.load_state(saved); eq(count(),2)
advance(12.999); for _,v in pairs(P.items) do eq(v.active,false) end
advance(.001)
for _,v in pairs(P.items) do eq(v.active,v.kind=="ammo_pistol") end
advance(10); for _,v in pairs(P.items) do eq(v.active,true) end
-- Save/load gameplay ownership and DM respawn reset.
reset(1); W.players[101].owned[2]=nil; W.players[101].selected=1
inventory=W.save_state(); now=100; W.load_state(inventory)
eq(W.has(101,2),false); eq(W.has(101,1),true)
W.players[101].ammo[2].reserve=96; W.players[101].hit_at=100.1
W.player_spawn(101); eq(W.has(101,2),true); eq(W.players[101].ammo[2].reserve,24)
eq(W.players[101].ammo[2].clip,12); eq(W.players[101].hit_at,nil)
dm=0; W.players[101].ammo[2].reserve=7; W.player_spawn(101)
eq(W.players[101].ammo[2].reserve,7,"SP hook does not erase loaded inventory")
-- Real slot remapping and W-v1 save compatibility.
inventory=W.save_state(); entities[201]=entities[101]; entities[101]=nil; slots={[201]=1,[102]=2}
W.load_state(inventory); eq(W.players[101],nil); eq(W.players[201].ammo[2].reserve,7)
inventory.version=1; inventory.slots[1].owned=nil
W.load_state(inventory); eq(W.has(201,1),true); eq(W.has(201,2),true)
-- Main hooks/classes wire pickups while retaining tokens and soldiers.
local game=require("main")
eq(type(game.classes.lua_token),"function"); eq(type(game.classes.monster_soldier_lua),"function")
eq(type(game.classes.item_spikes),"function"); eq(type(game.player_spawn),"function")
eq(game.save().pickups.version,1)
eq(game.player_input(201,{dt=0,time=now,impulse=3}),true,"do not forward missing Lua weapon to QC")
eq(game.player_input(201,{dt=0,time=now,impulse=20}),true)
eq(game.player_input(201,{dt=0,time=now,impulse=9}),false,"keep stock cheat")
eq(game.player_input(201,{dt=0,time=now,impulse=255}),false)
-- Exercise the actual main map/save/load path, not only module methods.
reset(); engine.find=function() return nil end
local mapammo=engine.spawn("item_shells"); game.classes.item_shells(mapammo)
local mapgun=engine.spawn("weapon_supershotgun"); game.classes.weapon_supershotgun(mapgun)
game.map_start("fake_world"); game.player_join(101)
eq(count(),2); touch(mapammo); eq(count(),1)
local whole=game.save(); eq(#whole.pickups.items,1)
game.load(whole); eq(count(),1); eq(entities[mapammo],nil); eq(entities[mapgun],nil)
eq(W.players[101].ammo[2].reserve,36)
dm=1; game.player_spawn(101); eq(W.players[101].ammo[2].reserve,24)
-- Extending the pickup definitions is sufficient for class registration.
W.register({slot=3,name="Test gun",model="models/test.iqm",magazine=6,reserve=0,
  max_reserve=30,pickup_ammo=6,draw=.1,holster=.1,fire=.2,interval=.2,semi=true})
P.definitions.weapon_test={kind="weapon",slot=3,label="Test gun",respawn=30,
  model="models/w_test.iqm",fallback="progs/g_shot.mdl"}
reset(); eq(W.has(101,3),false)
classes={}; P.install(classes); P.precache(); eq(type(classes.weapon_test),"function")
local testgun=spawn("weapon_test"); touch(testgun); eq(W.has(101,3),true)
eq(W.players[101].ammo[3].clip,6); eq(W.players[101].ammo[3].reserve,0)
local another=spawn("weapon_test"); touch(another); eq(W.players[101].ammo[3].reserve,6)
W.players[101].phase="idle"
W.player_input(101,{dt=0,time=0,impulse=3}); eq(W.players[101].pending,3)
-- Custom IQM path opt-in is precached and used; fallback is the safe default.
P.clear(); P.install({}, {custom_models=true}); P.precache()
testgun=spawn("ammo_pistol"); eq(entities[testgun].model,"models/ammo_pistol.iqm")
-- Pickup HUD is bottom-left for 1.5 seconds, still with no token rule active.
local texts={}
engine.net=function(k) return ({ammo_clip="12",ammo_reserve="24",tokens_total="0"})[k] end
engine.text=function(x,y,t) texts[#texts+1]={x=x,y=y,t=t} end
engine.fill=function() end
TEST_CLIENT.init(); now=10; TEST_CLIENT.net("pickup","Tactical Pistol")
TEST_CLIENT.draw(640,480,11.499); eq(texts[1].x,8); eq(texts[1].y,440)
eq(texts[1].t,"Tactical Pistol"); eq(texts[2].t,"12 / 24")
texts={}; TEST_CLIENT.draw(640,480,11.5); eq(#texts,1)
now=12; TEST_CLIENT.net("pickup","Tactical Pistol"); texts={}
TEST_CLIENT.draw(640,480,13); eq(#texts,2)
TEST_CLIENT.shutdown(); texts={}; TEST_CLIENT.draw(640,480,13); eq(#texts,1)
print(("PASS: %d assertions; pickup/inventory/aliases/respawn/save/HUD"):format(checks))
