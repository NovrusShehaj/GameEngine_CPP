// fuzz/fuzz_lua_sandbox.cpp
// M8-07: arbitrary text as a mod script. The sandbox must never crash, leak,
// hang past libFuzzer's timeout, or exceed its memory ceiling, whatever the
// script does: load it, then call every event the server can call.
#include "scripting/lua_sandbox.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    if (size > 64 * 1024) {
        return 0;
    }
    ge::scripting::SandboxLimits limits;
    limits.memoryBytes = std::size_t{4} * 1024 * 1024;
    limits.instructionsPerCall = 100'000;
    limits.maxFailures = 4;
    ge::scripting::LuaSandbox sandbox(limits);
    int hostCalls = 0;
    sandbox.registerFunction("log", [&](const std::vector<ge::scripting::ScriptValue>& args) {
        ++hostCalls;
        return args; // echo: exercises every value kind on the way back
    });
    sandbox.registerFunction("fail",
                             [](const std::vector<ge::scripting::ScriptValue>&)
                                 -> std::vector<ge::scripting::ScriptValue> {
                                 throw std::runtime_error("host refused");
                             });
    const std::string_view source(reinterpret_cast<const char*>(data), size);
    std::string error;
    if (sandbox.load("fuzz", source, &error)) {
        using V = ge::scripting::ScriptValue;
        const std::vector<std::vector<V>> calls = {
            {}, {1.0, 2.0, std::string("Rifle"), true}, {2.0, 1.0, 7.0}, {std::monostate{}}};
        for (const char* event : {"on_load", "on_kill", "on_round_end", "on_match_end", "f"}) {
            for (const auto& args : calls) {
                std::vector<V> results;
                (void)sandbox.call(event, args, &results, &error);
            }
        }
    }
    if (sandbox.memoryUsed() > limits.memoryBytes) {
        std::abort(); // the ceiling must hold
    }
    (void)hostCalls;
    return 0;
}
