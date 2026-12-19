-- Lua-owned pickups. Class callbacks are deferred until precache/map_start.
local weapons = require("weapons")
local M = {items = {}, pending = {}, legacy = true, custom_models = false}
M.definitions = {
  weapon_pistol = {kind="weapon", slot=2, label="Tactical Pistol", respawn=30,
    model="models/w_pistol.iqm", fallback="progs/g_shot.mdl"},
  weapon_axe = {kind="weapon", slot=1, label="Raven's Fury", respawn=30,
    model="models/w_axe.iqm", fallback="progs/g_shot.mdl"},
  ammo_pistol = {kind="ammo", slot=2, amount=12, label="Pistol ammo", respawn=20,
    model="models/ammo_pistol.iqm", fallback="maps/b_shell0.bsp"},
  ammo_pistol_big = {kind="ammo", slot=2, amount=36, label="Pistol ammo", respawn=20,
    model="models/ammo_pistol_big.iqm", fallback="maps/b_shell1.bsp"},
  item_medkit = {kind="health", amount=25, label="Medkit", respawn=20, on_demand=true,
    sound="items/health1.wav", model="models/medkit.iqm", fallback="maps/b_bh25.bsp"}
}
local FULL_HEALTH = 100
M.aliases = {
  weapon_shotgun="weapon_pistol", weapon_supershotgun="weapon_pistol",
  weapon_nailgun="weapon_pistol", weapon_supernailgun="weapon_pistol",
  weapon_grenadelauncher="weapon_pistol", weapon_rocketlauncher="weapon_pistol",
  weapon_lightning="weapon_pistol",
  item_shells="ammo_pistol", item_spikes="ammo_pistol",
  item_rockets="ammo_pistol", item_cells="ammo_pistol"
}
local sound = "weapons/pkup.wav"
local function vec(v) return {x=v.x or v[1] or 0,y=v.y or v[2] or 0,z=v.z or v[3] or 0} end
local function keys(t)
  local a={}; for k in pairs(t) do a[#a+1]=k end; table.sort(a); return a
end
local function resolve(class)
  return M.definitions[class] and class or (M.legacy and M.aliases[class] or nil)
end
local function model(d) return M.custom_models and d.model or d.fallback end
function M.precache()
  local placed={}
  for _,v in ipairs(M.pending) do placed[v.class]=true end
  for _,k in ipairs(keys(M.definitions)) do
    local d=M.definitions[k]
    if not d.on_demand or placed[k] then -- on_demand: only on maps that hold one
      engine.precache_model(model(d))
      if d.sound then engine.precache_sound(d.sound) end
    end
  end
  engine.precache_sound(sound)
end
local think
local function visible(item)
  local d=M.definitions[item.kind]
  engine.setmodel(item.id,model(d))
  engine.setsize(item.id,{-16,-16,0},{16,16,32})
  engine.set(item.id,{origin=vec(item.base),angles={x=0,y=item.yaw,z=0},
    solid=engine.SOLID_TRIGGER,movetype=engine.MOVETYPE_NONE})
end
local function hidden(item)
  engine.set(item.id,{solid=engine.SOLID_NOT})
  engine.setmodel(item.id,"")
end
local function touch(self, player)
  local item=M.items[self]
  if not item or not item.active then return end
  local p=engine.get(player)
  if not p or p.classname~="player" or type(p.health)~="number" or p.health<=0
      or not engine.slot(player) then return end
  local d=M.definitions[item.kind]
  local new, amount
  if d.kind=="health" then
    amount=math.max(0,math.min(d.amount,FULL_HEALTH-p.health))
    if amount>0 then engine.player_set(player,{health=p.health+amount}) end
  elseif d.kind=="weapon" then new,amount=weapons.give_weapon(player,d.slot)
  else amount=weapons.give_ammo(player,d.slot,d.amount) end
  if not new and amount==0 then return end
  -- Consume before any relink/sound/net callback, preventing double collection.
  item.active=false
  if engine.cvar("deathmatch")~=0 then
    item.respawn_at=engine.time()+d.respawn
    hidden(item)
    engine.think(self,d.respawn,think)
  else
    M.items[self]=nil
    engine.remove(self)
  end
  engine.sound(player,3,d.sound or sound,1,1)
  -- Report the amount actually accepted when reserve was almost full.
  local label=d.kind~="weapon" and ("%s +%d"):format(d.label,amount) or d.label
  -- net_set suppresses identical values in 0.6.3; force a new event for duplicates.
  engine.net_set(player,"pickup","")
  engine.net_set(player,"pickup",label)
end
think=function(id)
  local item=M.items[id]
  if not item then return end
  if not engine.get(id) then M.items[id]=nil; return end
  local now=engine.time()
  if not item.active then
    local left=item.respawn_at-now
    if left>1e-6 then engine.think(id,left,think); return end
    item.active=true; item.respawn_at=nil
    visible(item)
  end
  local phase=(now-item.born)*2
  engine.set(id,{angles={x=0,y=(item.yaw+(now-item.born)*90)%360,z=0},
    origin={x=item.base.x,y=item.base.y,z=item.base.z+2*math.sin(phase)}})
  engine.think(id,0.05,think)
end
local function attach(id, kind, base, yaw, phase, remaining)
  local now=engine.time()
  local item={id=id,kind=kind,base=vec(base),yaw=yaw or 0,born=now-(phase or 0),
    active=remaining==nil,respawn_at=remaining and now+remaining}
  M.items[id]=item
  if item.active then visible(item) else hidden(item) end
  engine.on(id,"touch",touch)
  engine.think(id,remaining and math.max(0.001,remaining) or 0.05,think)
  return id
end
function M.make(id, class)
  local kind=resolve(class)
  if not kind then return false end
  local e=engine.get(id)
  if not e then return false end
  attach(id,kind,e.origin,e.angles and e.angles.y or 0)
  return true
end
function M.spawn(class, pos)
  local kind=resolve(class)
  if not kind then return nil end
  local id=engine.spawn(kind)
  return attach(id,kind,pos,0)
end
-- Call before map parsing; callbacks only remember Lua-owned ids. Returning false
-- from a class handler cannot give ownership back, so disabled aliases aren't installed.
function M.install(classes, options)
  options=options or {}
  M.legacy=options.legacy~=false
  M.custom_models=options.custom_models==true
  for class in pairs(M.aliases) do classes[class]=nil end
  local function register(class)
    classes[class]=function(id) M.pending[#M.pending+1]={id=id,class=class} end
  end
  for _,class in ipairs(keys(M.definitions)) do register(class) end
  if M.legacy then for _,class in ipairs(keys(M.aliases)) do register(class) end end
end
function M.map_start()
  local pending=M.pending; M.pending={}
  for _,v in ipairs(pending) do M.make(v.id,v.class) end
end
function M.clear()
  for _,id in ipairs(keys(M.items)) do if engine.get(id) then engine.remove(id) end end
  for _,v in ipairs(M.pending) do if engine.get(v.id) then engine.remove(v.id) end end
  M.items={}; M.pending={}
end
function M.save_state()
  local now=engine.time()
  local out={version=1,items={}}
  for _,id in ipairs(keys(M.items)) do
    local v=M.items[id]
    out.items[#out.items+1]={kind=v.kind,base=vec(v.base),yaw=v.yaw,
      phase=now-v.born,remaining=v.respawn_at and math.max(0,v.respawn_at-now)}
  end
  return out
end
function M.load_state(data)
  M.clear() -- engine omits Lua-owned entities from its .sav; rebuild from plain data
  if not data then return end
  assert(data.version==1,"unsupported pickups save version")
  for _,v in ipairs(data.items or {}) do
    assert(M.definitions[v.kind],"unknown saved pickup")
    local id=engine.spawn(v.kind)
    attach(id,v.kind,v.base,v.yaw,v.phase,v.remaining)
  end
end
return M
