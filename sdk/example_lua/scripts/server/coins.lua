-- token entity: spins with a think function, touch gives it to the player
local coins = {}

local function spin(id)
  local e = engine.get(id)
  engine.set(id, { angles = { x = 0, y = (e.angles.y + 9) % 360, z = 0 } })
  engine.think(id, 0.05, spin)
end

function coins.make(id, on_pick)
  engine.setmodel(id, "progs/armor.mdl")
  engine.setsize(id, { -16, -16, 0 }, { 16, 16, 40 })
  engine.set(id, { solid = engine.SOLID_TRIGGER, movetype = engine.MOVETYPE_NONE,
                   skin = 2, effects = engine.EF_DIMLIGHT })
  engine.on(id, "touch", function(self, other)
    local o = engine.get(other)
    if not o or o.classname ~= "player" or o.health <= 0 then return end
    engine.sound(other, 3, "weapons/pkup.wav", 1, 1)
    engine.remove(self)
    on_pick(other, self)
  end)
  engine.think(id, 0.05 + engine.random() * 0.05, spin)
end

function coins.spawn(pos, on_pick)
  local id = engine.spawn("lua_token")
  engine.set(id, { origin = pos })
  coins.make(id, on_pick)
  return id
end

-- floor positions on a circle around `center` (only the ones that fit)
function coins.ring(center, n, radius)
  local out = {}
  for i = 1, n do
    local a = (i - 1) / n * 2 * math.pi
    local p = { x = center.x + math.cos(a) * radius, y = center.y + math.sin(a) * radius, z = center.z + 16 }
    local down = engine.trace(p, { x = p.x, y = p.y, z = p.z - 256 })
    if not down.startsolid and down.fraction < 1 then
      out[#out + 1] = { x = p.x, y = p.y, z = down.endpos.z }
    end
  end
  return out
end

return coins
