-- Test wrapper around the example's scripts/client/main.lua (copied to hud.lua by kapi.py):
-- prints what the HUD draws, whenever that changes.
local text, fill = engine.text, engine.fill
local drawn, last = {}, nil
engine.text = function(x, y, s, gold)
  drawn[#drawn + 1] = s
  text(x, y, s, gold)
end

local game = require("hud")
local draw = game.draw

function game.draw(w, h, time)
  drawn = {}
  draw(w, h, time)
  local now = "HUD " .. table.concat(drawn, " | ")
  if now ~= last then
    last = now
    engine.log(now)
  end
end

return game
