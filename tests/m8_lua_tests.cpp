// tests/m8_lua_tests.cpp
// M8-07: the Lua mod sandbox holds against hostile scripts.
#include "scripting/lua_sandbox.h"
#include "testing_framework.h"

#include <chrono>
#include <string>
#include <vector>

using ge::scripting::LuaSandbox;
using ge::scripting::SandboxLimits;
using ge::scripting::ScriptValue;

namespace
{
SandboxLimits tight()
{
    SandboxLimits limits;
    limits.memoryBytes = std::size_t{2} * 1024 * 1024;
    limits.instructionsPerCall = 200'000;
    limits.maxFailures = 100;
    return limits;
}

double asNumber(const ScriptValue& v)
{
    return std::holds_alternative<double>(v) ? std::get<double>(v) : -1.0;
}
} // namespace

TEST_CASE("M8-07 Lua: scripts call host functions and return values")
{
    LuaSandbox sandbox(tight());
    std::vector<std::string> logged;
    sandbox.registerFunction("log", [&](const std::vector<ScriptValue>& args) {
        REQUIRE(args.size() == 1);
        logged.push_back(std::get<std::string>(args[0]));
        return std::vector<ScriptValue>{};
    });
    sandbox.registerFunction("score", [](const std::vector<ScriptValue>&) {
        return std::vector<ScriptValue>{3.0, 2.0};
    });
    std::string error;
    REQUIRE(sandbox.load("mod", R"(
        kills = 0
        function on_kill(killer, victim, weapon, headshot)
            kills = kills + 1
            local a, d = game.score()
            game.log(string.format("%d %d %s %s %d-%d", killer, victim, weapon,
                                   tostring(headshot), a, d))
            return kills, "ok"
        end)",
                         &error));
    CHECK(sandbox.hasFunction("on_kill"));
    std::vector<ScriptValue> results;
    REQUIRE(sandbox.call("on_kill", {1.0, 7.0, std::string("Rifle"), true}, &results, &error));
    REQUIRE(results.size() == 2);
    CHECK(asNumber(results[0]) == 1.0);
    CHECK(std::get<std::string>(results[1]) == "ok");
    REQUIRE(logged.size() == 1);
    CHECK(logged[0] == "1 7 Rifle true 3-2");
    // A function the script never defined is not an error.
    CHECK(sandbox.call("on_round_end", {}, nullptr, &error));
    CHECK(sandbox.failures() == 0);
}

TEST_CASE("M8-07 Lua: dangerous libraries and functions are absent")
{
    LuaSandbox sandbox(tight());
    std::string error;
    REQUIRE(sandbox.load("probe", R"(
        function absent()
            return io == nil and os == nil and debug == nil and package == nil and
                   require == nil and coroutine == nil and load == nil and loadfile == nil and
                   dofile == nil and collectgarbage == nil and xpcall == nil and print == nil and
                   string.dump == nil and string.match == nil and string.gmatch == nil and
                   string.gsub == nil
        end
        function present()
            return string ~= nil and table ~= nil and math ~= nil and utf8 ~= nil and
                   pcall ~= nil and game ~= nil
        end)",
                         &error));
    std::vector<ScriptValue> r;
    REQUIRE(sandbox.call("absent", {}, &r, &error));
    CHECK(std::get<bool>(r.at(0)));
    REQUIRE(sandbox.call("present", {}, &r, &error));
    CHECK(std::get<bool>(r.at(0)));
}

TEST_CASE("M8-07 Lua: string.find is plain text, never a pattern")
{
    LuaSandbox sandbox(tight());
    std::string error;
    REQUIRE(sandbox.load("find", R"(
        function f() return string.find("a.b%c", ".") , string.find("aaa", "a+"), ("x(y"):find("(") end)",
                         &error));
    std::vector<ScriptValue> r;
    REQUIRE(sandbox.call("f", {}, &r, &error));
    REQUIRE(r.size() >= 3);
    CHECK(asNumber(r[0]) == 2.0); // the literal '.', not "any character"
    CHECK(std::holds_alternative<std::monostate>(r[2]) ||
          asNumber(r[2]) != 1.0); // "a+" literal: absent
}

TEST_CASE("M8-07 Lua: an infinite loop ends at the instruction budget, quickly")
{
    LuaSandbox sandbox(tight());
    std::string error;
    REQUIRE(sandbox.load("loop", "function spin() while true do end end", &error));
    const auto start = std::chrono::steady_clock::now();
    CHECK(!sandbox.call("spin", {}, nullptr, &error));
    const double seconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    CHECK(error.find("instruction budget") != std::string::npos);
    CHECK(seconds < 1.0);
    CHECK(sandbox.instructionsUsed() > 200'000);
    // The budget applies to loading too.
    LuaSandbox other(tight());
    CHECK(!other.load("top", "while true do end", &error));
    CHECK(error.find("instruction budget") != std::string::npos);
}

TEST_CASE("M8-07 Lua: pcall cannot swallow the budget or the memory ceiling")
{
    LuaSandbox sandbox(tight());
    std::string error;
    REQUIRE(sandbox.load("evade", R"(
        function evade_budget()
            while true do pcall(function() while true do end end) end
        end
        function evade_memory()
            local t = {}
            while true do
                pcall(function() t[#t + 1] = string.rep("x", 65536) end)
            end
        end)",
                         &error));
    CHECK(!sandbox.call("evade_budget", {}, nullptr, &error));
    CHECK(error.find("instruction budget") != std::string::npos);
    CHECK(!sandbox.call("evade_memory", {}, nullptr, &error));
    CHECK(sandbox.memoryUsed() <= tight().memoryBytes);
    // The state is still usable afterwards.
    REQUIRE(sandbox.load("after", "function ok() return 42 end", &error));
    std::vector<ScriptValue> r;
    REQUIRE(sandbox.call("ok", {}, &r, &error));
    CHECK(asNumber(r.at(0)) == 42.0);
}

TEST_CASE("M8-07 Lua: one huge allocation is refused by the memory ceiling")
{
    LuaSandbox sandbox(tight());
    std::string error;
    REQUIRE(sandbox.load("big", "function big() return #string.rep('x', 64 * 1024 * 1024) end",
                         &error));
    CHECK(!sandbox.call("big", {}, nullptr, &error));
    CHECK(error.find("memory") != std::string::npos);
    CHECK(sandbox.memoryUsed() <= tight().memoryBytes);
}

TEST_CASE("M8-07 Lua: bytecode and oversized sources are refused")
{
    LuaSandbox sandbox(tight());
    std::string error;
    CHECK(!sandbox.load("binary", std::string("\x1bLua\x54\x00garbage", 12), &error));
    CHECK(error.find("binary") != std::string::npos);
    SandboxLimits limits = tight();
    limits.maxSourceBytes = 64;
    LuaSandbox small(limits);
    CHECK(!small.load("big", std::string(65, ' '), &error));
    CHECK(error.find("too large") != std::string::npos);
}

TEST_CASE("M8-07 Lua: host functions accept only plain values, bounded")
{
    LuaSandbox sandbox(tight());
    int calls = 0;
    sandbox.registerFunction("log", [&](const std::vector<ScriptValue>&) {
        ++calls;
        return std::vector<ScriptValue>{};
    });
    sandbox.registerFunction("fail",
                             [](const std::vector<ScriptValue>&) -> std::vector<ScriptValue> {
                                 throw std::runtime_error("refused");
                             });
    std::string error;
    REQUIRE(sandbox.load("args", R"(
        function table_arg() game.log({}) end
        function function_arg() game.log(print or function() end) end
        function long_arg() game.log(string.rep("x", 5000)) end
        function host_error() game.fail() end
        function caught() return pcall(game.fail) end)",
                         &error));
    CHECK(!sandbox.call("table_arg", {}, nullptr, &error));
    CHECK(error.find("must be nil, boolean, number or string") != std::string::npos);
    CHECK(!sandbox.call("function_arg", {}, nullptr, &error));
    CHECK(!sandbox.call("long_arg", {}, nullptr, &error));
    CHECK(error.find("too long") != std::string::npos);
    CHECK(!sandbox.call("host_error", {}, nullptr, &error));
    CHECK(error.find("refused") != std::string::npos);
    std::vector<ScriptValue> r;
    REQUIRE(sandbox.call("caught", {}, &r, &error)); // an ordinary error stays catchable
    CHECK(!std::get<bool>(r.at(0)));
    CHECK(calls == 0);
}

TEST_CASE("M8-07 Lua: a script that keeps failing is disabled")
{
    SandboxLimits limits = tight();
    limits.maxFailures = 3;
    LuaSandbox sandbox(limits);
    std::string error;
    REQUIRE(sandbox.load("bad", "function boom() error('boom') end", &error));
    CHECK(!sandbox.call("boom", {}, nullptr, &error));
    CHECK(!sandbox.call("boom", {}, nullptr, &error));
    CHECK(!sandbox.disabled());
    CHECK(!sandbox.call("boom", {}, nullptr, &error));
    CHECK(sandbox.disabled());
    CHECK(!sandbox.call("boom", {}, nullptr, &error));
    CHECK(error.find("disabled") != std::string::npos);
}

TEST_CASE("M8-07 Lua: __gc finalizers are refused (Lua runs them with hooks off)")
{
    // Found by the fuzz seed corpus: Lua 5.4 disables debug hooks while it
    // runs __gc metamethods, so a finalizer's loop escaped the instruction
    // budget and hung the host when the state was collected or closed.
    const auto start = std::chrono::steady_clock::now();
    {
        LuaSandbox sandbox(tight());
        std::string error;
        CHECK(!sandbox.load("gc", "setmetatable({}, {__gc = function() while true do end end})",
                            &error));
        CHECK(error.find("__gc") != std::string::npos);
        // Other metatables still work.
        REQUIRE(sandbox.load("ok", R"(
            local mt = {__index = function(t, k) return k .. "!" end}
            v = setmetatable({}, mt).hello)",
                             &error));
    } // closing the state must not run any finalizer loop
    CHECK(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < 2.0);
}

TEST_CASE("M8-07 Lua: string.rep of empty strings cannot spin outside the budget")
{
    // string.rep loops in C (no instruction hook). With an empty string and
    // separator its length check never fires, so rep("", 1e15) spun ~1e15
    // times: found while auditing the C library calls after the __gc escape.
    LuaSandbox sandbox(tight());
    std::string error;
    REQUIRE(sandbox.load("rep", R"(
        function empty() return #string.rep("", 1e15), #("x"):rep(3, "") end
        function huge() return #string.rep("x", 2^40) end)",
                         &error));
    const auto start = std::chrono::steady_clock::now();
    std::vector<ScriptValue> r;
    REQUIRE(sandbox.call("empty", {}, &r, &error));
    CHECK(asNumber(r.at(0)) == 0.0);
    CHECK(asNumber(r.at(1)) == 3.0);
    CHECK(!sandbox.call("huge", {}, nullptr, &error)); // refused before allocating
    CHECK(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < 1.0);
}

TEST_CASE("M8-07 Lua: table.move and #-driven table loops cannot spin outside the budget")
{
    // table.move loops in C over a script-chosen range; table.insert/remove
    // shift elements in C over #t, which a __len metamethod could inflate.
    // Both were found auditing the C library after the __gc and rep escapes.
    LuaSandbox sandbox(tight());
    std::string error;
    REQUIRE(sandbox.load("move", R"(
        function move() table.move({}, 1, 1e15, 2) end
        function small() local t = table.move({1, 2, 3}, 1, 3, 2) return #t end
        function len() setmetatable({}, {__len = function() return 1e15 end}) end)",
                         &error));
    const auto start = std::chrono::steady_clock::now();
    CHECK(!sandbox.call("move", {}, nullptr, &error));
    CHECK(error.find("table.move") != std::string::npos);
    std::vector<ScriptValue> r;
    REQUIRE(sandbox.call("small", {}, &r, &error));
    CHECK(asNumber(r.at(0)) == 4.0);
    CHECK(!sandbox.call("len", {}, nullptr, &error));
    CHECK(error.find("__len") != std::string::npos);
    CHECK(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() < 1.0);
}

TEST_CASE("M8-07 Lua: C-side work per instruction is bounded by time and allocation charges")
{
    // Found by the fuzzer: each VM instruction can make C do O(length) work on
    // a large string (copying, comparing), which the instruction count does not
    // see. Allocation is charged to the budget, no allocation may exceed
    // maxAllocationBytes, and a wall-clock deadline is checked every 100
    // instructions.
    LuaSandbox sandbox(tight());
    std::string error;
    REQUIRE(sandbox.load("amplify", R"(
        local t = {}
        function churn() while true do t[#t + 2] = string.rep("x", 65536) end end
        local a, b = string.rep("x", 200000), string.rep("x", 199999) .. "x"
        function compare() local n = 0 while true do if a == b then n = n + 1 end end end
        function too_big() return #string.rep("x", 300000) end)",
                         &error));
    auto timed = [&](const char* function) {
        const auto start = std::chrono::steady_clock::now();
        CHECK(!sandbox.call(function, {}, nullptr, &error));
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    };
    CHECK(timed("churn") < 0.5);
    CHECK(error.find("budget") != std::string::npos);
    CHECK(timed("compare") < 0.5);
    CHECK(error.find("time budget") != std::string::npos);
    CHECK(timed("too_big") < 0.5);
    CHECK(error.find("memory") != std::string::npos);
}
