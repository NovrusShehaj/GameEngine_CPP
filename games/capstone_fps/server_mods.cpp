// games/capstone_fps/server_mods.cpp
// M8-07: Lua server mods for Capstone A (see server_mods.h).
#include "server_mods.h"

#include <fstream>
#include <sstream>

namespace capstone
{

using ge::scripting::ScriptValue;

ServerMods::ServerMods(ge::net::DedicatedServer& server,
                       std::function<void(const std::string&)> log)
    : m_server(server), m_log(std::move(log))
{
    m_server.setEventListener([this](std::string_view event) { onEvent(event); });
}

ServerMods::~ServerMods()
{
    m_server.setEventListener({});
}

bool ServerMods::load(const std::filesystem::path& file, std::string* error)
{
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec || size > ge::scripting::SandboxLimits{}.maxSourceBytes) {
        if (error != nullptr) {
            *error = ec ? "cannot read " + file.string() : file.string() + " is too large";
        }
        return false;
    }
    std::ifstream in(file, std::ios::binary);
    std::ostringstream source;
    source << in.rdbuf();

    Mod mod;
    mod.name = file.stem().string();
    // Mod calls run inside the server tick (15.6 ms at 64 Hz), so a call gets
    // 200,000 instructions (about 1 ms here) and 5 ms, not the sandbox defaults.
    ge::scripting::SandboxLimits limits;
    limits.instructionsPerCall = 200'000;
    limits.secondsPerCall = 0.005; // and never more than 5 ms of wall time
    mod.sandbox = std::make_unique<ge::scripting::LuaSandbox>(limits);
    const std::string name = mod.name;
    auto text = [](const std::vector<ScriptValue>& args) {
        if (args.empty() || !std::holds_alternative<std::string>(args[0])) {
            throw std::invalid_argument("expects a string");
        }
        return std::get<std::string>(args[0]);
    };
    mod.sandbox->registerFunction("log", [this, name, text](const std::vector<ScriptValue>& args) {
        m_log("mod " + name + ": " + text(args));
        return std::vector<ScriptValue>{};
    });
    mod.sandbox->registerFunction("announce", [this, text](const std::vector<ScriptValue>& args) {
        m_server.announce(text(args));
        return std::vector<ScriptValue>{};
    });
    mod.sandbox->registerFunction("score", [this](const std::vector<ScriptValue>&) {
        const auto& score = m_server.match().state().score;
        return std::vector<ScriptValue>{static_cast<double>(score[ge::gameplay::kAttackers]),
                                        static_cast<double>(score[ge::gameplay::kDefenders])};
    });
    mod.sandbox->registerFunction("round", [this](const std::vector<ScriptValue>&) {
        return std::vector<ScriptValue>{static_cast<double>(m_server.match().state().round)};
    });
    mod.sandbox->registerFunction("players", [this](const std::vector<ScriptValue>&) {
        double humans = 0;
        double bots = 0;
        for (const auto& [id, p] : m_server.match().state().players) {
            (void)id;
            (p.bot ? bots : humans) += 1;
        }
        return std::vector<ScriptValue>{humans, bots};
    });
    mod.sandbox->registerFunction("status", [this](const std::vector<ScriptValue>&) {
        return std::vector<ScriptValue>{m_server.console("status")};
    });
    std::string why;
    if (!mod.sandbox->load(mod.name, source.str(), &why) ||
        !mod.sandbox->call("on_load", {}, nullptr, &why)) {
        if (error != nullptr) {
            *error = mod.name + ": " + why;
        }
        return false;
    }
    m_mods.push_back(std::move(mod));
    return true;
}

void ServerMods::dispatch(const char* function, const std::vector<ScriptValue>& args)
{
    for (Mod& mod : m_mods) {
        if (mod.sandbox->disabled()) {
            continue;
        }
        std::string error;
        if (!mod.sandbox->call(function, args, nullptr, &error)) {
            m_log("mod " + mod.name + ": " + function + " failed: " + error +
                  (mod.sandbox->disabled() ? " (mod disabled)" : ""));
        }
    }
}

void ServerMods::onEvent(std::string_view event)
{
    std::istringstream in{std::string(event)};
    std::string kind;
    in >> kind;
    const auto number = [&]() -> ScriptValue {
        double v = 0;
        return in >> v ? ScriptValue{v} : ScriptValue{};
    };
    if (kind == "kill") {
        const ScriptValue killer = number();
        const ScriptValue victim = number();
        std::string weapon;
        in >> weapon;
        unsigned headshot = 0;
        in >> headshot;
        dispatch("on_kill", {killer, victim, weapon, headshot != 0});
    } else if (kind == "round") {
        const ScriptValue winner = number();
        const ScriptValue reason = number();
        const ScriptValue round = number();
        dispatch("on_round_end", {winner, reason, round});
    } else if (kind == "plant") {
        dispatch("on_plant", {number()});
    } else if (kind == "defuse") {
        dispatch("on_defuse", {number()});
    } else if (kind == "detonate") {
        dispatch("on_detonate", {});
    } else if (kind == "match") {
        dispatch("on_match_end", {number()});
    }
}

} // namespace capstone
