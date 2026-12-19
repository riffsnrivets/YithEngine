-- Yith Engine SDK example: client HUD (pickups, ammo, token rule, campaign). It only
-- draws what the server sent; it cannot change the game.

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

local function centered(w, y, text, gold)
  engine.text((w - #text * 8) // 2, y, text, gold)
end

local function box(x, y, text, gold)
  engine.fill(x - 3, y - 3, #text * 8 + 6, 14, 0, 0.55)
  engine.text(x, y, text, gold)
end

function game.draw(w, h, time)
  if engine.net("the_end") == "1" then
    engine.fill(0, 0, w, h, 0, 0.85)
    engine.fill(w // 2 - 80, h // 2 - 34, 160, 1, 254, 1)
    centered(w, h // 2 - 24, "THE END", true)
    centered(w, h // 2 - 6, "You made it through both levels.")
    centered(w, h // 2 + 14, "FIRE: play again   ESC: menu")
    engine.fill(w // 2 - 80, h // 2 + 30, 160, 1, 254, 1)
    return
  end
  if engine.net("campaign") == "1" then
    local health = math.max(0, engine.stat("health"))
    box(8, math.max(4, h - 60), ("HEALTH %d"):format(health), health <= 25)
    local goal = engine.net("goal") or ""
    box(w - #goal * 8 - 8, 8, goal, goal:sub(1, 2) == "GO")
  end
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
