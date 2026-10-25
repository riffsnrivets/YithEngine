-- Zero Engine SDK example: client HUD for the token rule. It only draws what
-- the server sent ("tokens", "tokens_total"); it cannot change the game.

local game = {}
local flash_until = 0
local pickup, pickup_until = "", 0

function game.init()
  pickup, pickup_until, flash_until = "", 0, 0
end
game.shutdown = game.init

function game.net(key, value)
  if key == "pickup" then
    pickup = tostring(value or "")
    pickup_until = engine.time() + 1.5
  end
  if key == "tokens" and tonumber(value) and tonumber(value) > 0 then
    flash_until = engine.time() + 0.6
  end
end

function game.draw(w, h, time)
  if pickup ~= "" and time < pickup_until then
    local y = math.max(4, h - 40)
    engine.fill(5, y - 3, #pickup * 8 + 6, 14, 0, 0.55)
    engine.text(8, y, pickup, true)
  end
  local clip, reserve = tonumber(engine.net("ammo_clip")), tonumber(engine.net("ammo_reserve"))
  if clip and reserve then
    local ammo = ("%d / %d"):format(clip, reserve)
    local ax, ay = math.max(4, w - #ammo * 8 - 12), math.max(4, h - 40)
    engine.fill(ax - 3, ay - 3, #ammo * 8 + 6, 14, 0, 0.55)
    engine.text(ax, ay, ammo, false)
  end
  local total = tonumber(engine.net("tokens_total") or "")
  if not total or total == 0 then return end
  local got = tonumber(engine.net("tokens") or "0") or 0
  local label = ("TOKENS %d/%d"):format(got, total)
  local x, y = w - #label * 8 - 8, 8   -- top right, clear of console notify lines
  engine.fill(x - 3, y - 3, #label * 8 + 6, 14, 0, 0.55)
  engine.text(x, y, label, time < flash_until or got == total)
  -- one pip per token
  for i = 1, total do
    engine.fill(x + (i - 1) * 10, y + 13, 8, 3, i <= got and 192 or 8, 1)
  end
end

return game
