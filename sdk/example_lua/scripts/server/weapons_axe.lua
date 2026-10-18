return {
  name = "Raven's Fury", slot = 1, model = "models/v_axe.iqm",
  interval = 0.5, draw = 0.3, holster = 0.25, fire = 0.5,
  hit_delay = 0.2, range = 64, damage = 20,
  shoot = function(player, state, def)
    engine.melee(player, def.range, def.damage)
  end
}
