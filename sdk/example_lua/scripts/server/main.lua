-- Zero Engine SDK example: a score rule written in Lua, running next to the
-- QuakeC game. Five spinning tokens are placed around the player start; picking
-- one up gives a point. The rule (spawn, think, touch, score, messages) lives
-- entirely here; QuakeC owns everything else.

local coins = require("coins")

local game = { classes = {} }
local score = {}          -- player id -> points
local total = 0

function game.map_start(mapname)
  engine.precache_model("progs/armor.mdl")
  engine.precache_sound("weapons/pkup.wav")
  engine.precache_sound("misc/talk.wav")

  local start = engine.find("info_player_start")
  if not start then
    print("lua: no info_player_start on " .. mapname .. ", no tokens")
    return
  end
  local o = engine.get(start).origin
  total = coins.ring(o, 5, 96, function(player)
    score[player] = (score[player] or 0) + 1
    local n = score[player]
    if n == total then
      engine.centerprint(player, "ALL " .. total .. " TOKENS!\n\nscore rule written in Lua")
      engine.sound(player, 0, "misc/talk.wav", 1, 1)
    else
      engine.centerprint(player, "TOKEN " .. n .. " / " .. total)
    end
  end)
  print(("lua: %d tokens around the start of %s"):format(total, mapname))
end

function game.player_join(player)
  score[player] = score[player] or 0
end

function game.player_leave(player)
  score[player] = nil
end

-- a class QuakeC does not know: maps can place "lua_token" entities directly
game.classes.lua_token = function(id)
  coins.make(id, function(player)
    score[player] = (score[player] or 0) + 1
    engine.centerprint(player, "BONUS TOKEN")
  end)
  total = total + 1
end

return game
