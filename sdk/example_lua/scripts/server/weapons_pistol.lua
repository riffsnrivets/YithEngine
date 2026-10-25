-- Gameplay values are SDK defaults, not measurements of the historical MDL.
return {
  name = "Tactical Pistol (.45)", slot = 2, model = "models/v_pistol.iqm",
  magazine = 12, reserve = 24, max_reserve = 96, pickup_ammo = 12, interval = 0.25, semi = true,
  draw = 0.35, holster = 0.25, reload = 1.6, fire = 0.25,
  damage = 18, spread = {x = 0.01, y = 0.01}, range = 4096, kick = 2,   -- degrees, muzzle up (engine.view_kick: positive = up)
  empty_sound = "weapons/tink1.wav",
  shoot = function(player, state, def)
    engine.fire_bullets(player, {
      count = 1, spread = {x = def.spread.x, y = def.spread.y},
      range = def.range, damage = def.damage,
      on_hit = function(hit)
        return def.damage * ((hit.group == 1 or hit.part == "head") and 2.5 or 1)
      end
    })
    engine.view_kick(player, def.kick)
  end
}
