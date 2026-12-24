-- games/capstone_fps/mods/announcer.lua
-- A sample Capstone A server mod (M8-07): kill streaks and round summaries.
-- Load with: geserver --accounts ... --mod share/GameEngine/mods/announcer.lua
-- Mods run sandboxed (docs/MODDING.md): no files, no network, no OS access.

local streaks = {}
local headshots = 0

function on_load()
  game.log("announcer ready")
end

function on_kill(killer, victim, weapon, headshot)
  streaks[victim] = 0
  if killer == victim then
    return
  end
  streaks[killer] = (streaks[killer] or 0) + 1
  if headshot then
    headshots = headshots + 1
  end
  local n = streaks[killer]
  if n == 3 then
    game.announce("Player " .. killer .. " is on a 3 kill streak")
  elseif n == 5 then
    game.announce("Player " .. killer .. " is unstoppable: 5 in a row")
  end
end

function on_round_end(winner, reason, round)
  local attackers, defenders = game.score()
  local names = { "attackers", "defenders" }
  game.log(string.format("round %d to the %s (%d-%d), %d headshots so far",
    round, names[winner] or "?", attackers, defenders, headshots))
end

function on_match_end(winner)
  local humans, bots = game.players()
  game.log(string.format("match over, team %d won; %d humans and %d bots played",
    winner, humans, bots))
end
