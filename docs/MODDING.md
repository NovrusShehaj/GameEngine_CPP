# Server mods (Lua)

`geserver` runs Lua 5.4 mods: small scripts that react to match events,
announce things to players and report to the server console.

```sh
geserver --accounts accounts.txt --bots --mod share/GameEngine/mods/announcer.lua
```

`--mod` can be repeated; each mod runs in its own sandbox. A mod that fails to
load stops the server with the reason, so a typo cannot go unnoticed.

## What a mod can do

Define any of these functions; the server calls them as the match unfolds:

| Event | Arguments |
| --- | --- |
| `on_load()` | after the script ran once |
| `on_kill(killer, victim, weapon, headshot)` | player ids (numbers), weapon name, boolean |
| `on_round_end(winner, reason, round)` | team 1 attackers / 2 defenders; reason 1 elimination, 2 time, 3 bomb, 4 defuse |
| `on_plant(player)`, `on_defuse(player)`, `on_detonate()` | the bomb |
| `on_match_end(winner)` | the winning team |

And call these, in the global table `game`:

| Function | Does |
| --- | --- |
| `game.log(text)` | prints `mod <name>: text` on the server console |
| `game.announce(text)` | shows `text` to every player and spectator (printable ASCII, 160 characters) |
| `game.score()` | returns attackers, defenders (rounds won) |
| `game.round()` | returns the current round |
| `game.players()` | returns connected humans, bots |
| `game.status()` | returns the console's `status` text |

`share/GameEngine/mods/announcer.lua` is a complete example: kill streaks and a
summary after every round.

Mods observe; they cannot move players, change money or alter the rules. That
keeps demos and client prediction exact: a recording replays to the same
result with or without mods.

## The sandbox

Mods are untrusted code, so each one runs under limits it cannot lift:

- **Libraries:** `string`, `table`, `math`, `utf8` and the safe parts of the
  base library. There is no `io`, `os`, `require`/`package`, `debug`,
  `coroutine`, `load`, `loadfile`, `dofile`, `collectgarbage`, `xpcall` or
  `print`, and precompiled bytecode is refused.
- **Time:** every call gets 200,000 Lua instructions and 5 ms of wall time.
  Allocations are charged against the instruction budget. `pcall` cannot catch
  a budget overrun.
- **Memory:** 16 MiB for the whole mod, and no single string or table part over
  256 KiB.
- **Restricted functions:** Lua patterns are unavailable: `string.match`,
  `gmatch` and `gsub` are removed and `string.find` matches plain text only.
  `string.rep` of empty strings is answered without looping. `table.move` is
  limited to 2^20 elements. `setmetatable` refuses `__gc` and `__len`. Each of
  these ran in C outside the budget (the pattern matcher can be super-linear,
  and Lua runs `__gc` with hooks off).
- **Failures:** a mod whose calls fail eight times (an error, an exhausted
  budget or memory) is disabled for the rest of the server's life, with a
  console line saying so.

The limits are enforced by `ge::scripting::LuaSandbox`
(`scripting/lua_sandbox.h`), which games can use for their own scripting. Its
tests (`tests/m8_lua_tests.cpp`) and fuzzer (`fuzz/fuzz_lua_sandbox.cpp`) cover
every escape listed above.
