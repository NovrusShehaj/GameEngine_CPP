// games/capstone_fps/server_mods.h
// M8-07: Lua server mods for Capstone A (geserver --mod FILE.lua).
//
// Each mod runs in its own ge::scripting::LuaSandbox. Mods observe the match
// and talk to players; they cannot change the simulation, so demos and
// client prediction stay exact.
//
// Events a mod may define (all optional):
//   on_load()                                  after the script loaded
//   on_kill(killer, victim, weapon, headshot)  ids are numbers, weapon a name
//   on_round_end(winner_team, reason, round)   team 1 attackers, 2 defenders;
//                                              reason 1 elimination, 2 time,
//                                              3 bomb, 4 defuse
//   on_plant(player)  on_defuse(player)  on_detonate()
//   on_match_end(winner_team)
// Functions a mod may call (table `game`):
//   game.log(text)       server console line "mod <name>: text"
//   game.announce(text)  shown to every player (printable ASCII, 160 chars)
//   game.score()         attackers, defenders (rounds won)
//   game.round()         the current round number
//   game.players()       connected humans, bots
//   game.status()        the console's `status` text (read-only)
#pragma once

#include "net/session.h"
#include "scripting/lua_sandbox.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace capstone
{

class ServerMods
{
public:
    // `log` receives every console line a mod produces.
    ServerMods(ge::net::DedicatedServer& server, std::function<void(const std::string&)> log);
    ~ServerMods();
    ServerMods(const ServerMods&) = delete;
    ServerMods& operator=(const ServerMods&) = delete;
    ServerMods(ServerMods&&) = delete;
    ServerMods& operator=(ServerMods&&) = delete;

    // Loads one mod; false (with the reason) if it cannot be read or run.
    bool load(const std::filesystem::path& file, std::string* error);
    // Dispatches one server event text to every mod.
    void onEvent(std::string_view event);
    std::size_t count() const noexcept
    {
        return m_mods.size();
    }

private:
    struct Mod {
        std::string name;
        std::unique_ptr<ge::scripting::LuaSandbox> sandbox;
    };
    void dispatch(const char* function, const std::vector<ge::scripting::ScriptValue>& args);

    ge::net::DedicatedServer& m_server;
    std::function<void(const std::string&)> m_log;
    std::vector<Mod> m_mods;
};

} // namespace capstone
