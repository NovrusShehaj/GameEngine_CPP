// tests/m8_review_tests.cpp
// Regression tests for the M8 review findings: the Lua sandbox, saved client
// bindings and the connection rate limiter. The crash reporter's are in
// m8_crash_pipeline_test.py, since they need a process that crashes.
#include "common/saved_bindings.h"
#include "core/input_mapping.h"
#include "net/connect_limiter.h"
#include "scripting/lua_sandbox.h"
#include "testing_framework.h"

#include <chrono>
#include <cstdint>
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

double secondsSince(std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}
} // namespace

TEST_CASE("M8 review: a __len added after setmetatable cannot make table.insert spin")
{
    // setmetatable refuses __len, but a metatable stays mutable: add __len
    // afterwards and table.insert/remove shifted #t elements in C, outside
    // the instruction budget. The real attack returns 1e15 and hangs the
    // server; 2^26 keeps the unfixed run finite (a few seconds of C loop).
    LuaSandbox sandbox(tight());
    std::string error;
    REQUIRE(sandbox.load("len", R"(
        local function inflated()
            local mt = {}
            local t = setmetatable({}, mt)
            mt.__len = function() return 2^26 end
            return t
        end
        function insert() table.insert(inflated(), 1, nil) end
        function remove() table.remove(inflated(), 1) end)",
                         &error));
    auto start = std::chrono::steady_clock::now();
    CHECK(!sandbox.call("insert", {}, nullptr, &error));
    CHECK(error.find("table.insert") != std::string::npos);
    CHECK(secondsSince(start) < 1.0);
    start = std::chrono::steady_clock::now();
    CHECK(!sandbox.call("remove", {}, nullptr, &error));
    CHECK(error.find("table.remove") != std::string::npos);
    CHECK(secondsSince(start) < 1.0);
}

TEST_CASE("M8 review: the bounded table.insert and table.remove behave like Lua's")
{
    LuaSandbox sandbox(tight());
    std::string error;
    REQUIRE(sandbox.load("table", R"(
        function run()
            local t = {}
            table.insert(t, "b")
            table.insert(t, 1, "a")
            table.insert(t, "d")
            table.insert(t, 3, "c")
            local joined = table.concat(t)
            local last = table.remove(t)
            local first = table.remove(t, 1)
            local bad = pcall(table.insert, t, 9, "x")
            return joined, last, first, table.concat(t), #t, bad
        end)",
                         &error));
    std::vector<ScriptValue> r;
    REQUIRE(sandbox.call("run", {}, &r, &error));
    REQUIRE(r.size() == 6);
    CHECK(std::get<std::string>(r[0]) == "abcd");
    CHECK(std::get<std::string>(r[1]) == "d");
    CHECK(std::get<std::string>(r[2]) == "a");
    CHECK(std::get<std::string>(r[3]) == "bc");
    CHECK(asNumber(r[4]) == 2.0);
    CHECK(!std::get<bool>(r[5])); // position out of bounds
}

TEST_CASE("M8 review: an erroring __index on _G cannot abort the host")
{
    // The host looked callbacks up with lua_getglobal outside any protected
    // call, so the missing on_load ran this __index unprotected: the error
    // reached Lua's panic handler and aborted the whole server.
    LuaSandbox sandbox(tight());
    std::string error;
    REQUIRE(sandbox.load("hostile", R"(
        function on_tick() return 7 end
        setmetatable(_G, {__index = function() error("boom") end,
                          __newindex = function() error("boom") end}))",
                         &error));
    CHECK(!sandbox.hasFunction("on_load"));
    CHECK(sandbox.hasFunction("on_tick"));
    CHECK(sandbox.call("on_load", {}, nullptr, &error)); // missing: not an error
    std::vector<ScriptValue> r;
    REQUIRE(sandbox.call("on_tick", {}, &r, &error));
    CHECK(asNumber(r.at(0)) == 7.0);
}

TEST_CASE("M8 review: saved client bindings keep the Gameplay context active")
{
    // deserialize() restores bindings only, and the client installed the
    // result as is: with no context active, every Gameplay binding (move,
    // fire, Escape) was dead after a player saved custom bindings.
    ge::InputMapping defaults = ge::makeDefaultShooterMapping();
    REQUIRE(defaults.isContextActive("Gameplay"));
    ge::InputMapping custom = defaults;
    REQUIRE(custom.rebindKeyboardMouse("MoveForward", ge::InputMapping::BindingSlot::AxisPositive,
                                       ge::InputSource::key(ge::Key::Up)));

    ge::InputMapping loaded;
    std::string error;
    REQUIRE(capstone::applySavedBindings(defaults, custom.serialize(), loaded, &error));
    CHECK(loaded.activeContexts() == defaults.activeContexts());

    ge::InputDeviceState devices;
    devices.keys[static_cast<std::size_t>(ge::Key::Up)] = true;
    loaded.update(devices, 1.0f / 60.0f);
    CHECK(loaded.axis("MoveForward") > 0.5f); // the saved binding, and live

    // A file that does not parse leaves the mapping alone.
    CHECK(!capstone::applySavedBindings(defaults, "not bindings", loaded, &error));
    CHECK(loaded.activeContexts() == defaults.activeContexts());
}

TEST_CASE("M8 review: the connect limiter admits players again after ENet's clock wraps")
{
    // ENet's clock is 32-bit milliseconds and wraps after 49.7 days. The
    // limiter only refilled while `now` was past the bucket's last time, so
    // an exhausted bucket refused every new connection until the clock caught
    // up 49.7 days later, or the server restarted.
    const ge::net::ConnectLimits limits;
    ge::net::ConnectLimiter limiter(limits);
    const double beforeWrap = 4294967.0; // seconds, just before 2^32 ms
    std::uint32_t address = 1;
    for (; address <= static_cast<std::uint32_t>(limits.globalBurst); ++address) {
        REQUIRE(limiter.admit(address, beforeWrap));
    }
    CHECK(!limiter.admit(address++, beforeWrap)); // the global burst is spent

    CHECK(!limiter.admit(address++, 0.0));    // the clock wrapped: no time has passed yet
    CHECK(limiter.admit(address++, 10.0));    // ten seconds later, room again
    CHECK(limiter.admit(address++, 86400.0)); // and a day later
}
