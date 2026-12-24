// engine/include/scripting/lua_sandbox.h
// M8-07: a Lua 5.4 sandbox for untrusted mod scripts.
//
// One script per sandbox, each in its own Lua state. A script can only:
//   - use the base, string, table, math and utf8 libraries, minus everything
//     that reaches outside the state or escapes the limits below: no io, os,
//     package/require, debug, coroutine, load/loadfile/dofile, collectgarbage,
//     xpcall, print, string.dump, and no Lua patterns (string.match, gmatch,
//     gsub; string.find is plain-text only), since the pattern matcher runs in
//     C outside the instruction budget and some patterns are super-linear;
//     no __gc metamethods, which Lua runs with debug hooks disabled; and no
//     __len metamethods, string.rep of empty strings, or table.move,
//     table.insert or table.remove over more than 2^20 elements, which would
//     loop in C outside the budget;
//   - call the host functions registered in the global table `game`, with
//     nil, boolean, number and string arguments only.
// Every load and every call has an instruction budget, a wall-clock deadline
// (checked every 100 instructions) and the whole state a memory ceiling; no
// single allocation may exceed `maxAllocationBytes`, and allocated bytes are
// charged to the instruction budget. That bounds the C-side work one
// instruction can do (comparing, searching or copying a string is O(length)),
// so a call overruns its deadline by milliseconds at most. `pcall` cannot
// swallow any of these. Text chunks only: bytecode is refused. A script that
// fails `maxFailures` times is disabled. The host reads the script's globals
// raw and inside a protected call, so nothing a script does to _G (an
// erroring __index, say) can raise an error outside protection, which would
// abort the process.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ge::scripting
{

// A value crossing the boundary: nil, boolean, number or string.
using ScriptValue = std::variant<std::monostate, bool, double, std::string>;

struct SandboxLimits {
    std::size_t memoryBytes = std::size_t{16} * 1024 * 1024;  // the state's whole heap
    std::uint64_t instructionsPerCall = 2'000'000;            // each load and each call
    double secondsPerCall = 0.05;                             // wall clock, each load and call
    std::size_t maxAllocationBytes = std::size_t{256} * 1024; // largest string or table part
    std::size_t maxSourceBytes = std::size_t{256} * 1024;
    std::size_t maxStringArgument = 4096; // per string passed to a host function
    unsigned maxFailures = 8;             // then the script is disabled
};

class LuaSandbox
{
public:
    // Host functions may throw std::exception; the message becomes a script error.
    using HostFunction = std::function<std::vector<ScriptValue>(const std::vector<ScriptValue>&)>;

    explicit LuaSandbox(SandboxLimits limits = {});
    ~LuaSandbox();
    LuaSandbox(const LuaSandbox&) = delete;
    LuaSandbox& operator=(const LuaSandbox&) = delete;
    LuaSandbox(LuaSandbox&&) = delete;
    LuaSandbox& operator=(LuaSandbox&&) = delete;

    // Adds game.<name>. Call before load(). Throws std::runtime_error if the
    // state is out of memory.
    void registerFunction(const std::string& name, HostFunction function);
    // Compiles and runs one text chunk, within the budget.
    bool load(std::string_view chunkName, std::string_view source, std::string* error = nullptr);
    // Calls the global function `name` if the script defined one (a raw
    // global: _G's metatable is not consulted); a missing function is not an
    // error. False on a script error, an exhausted budget
    // or memory, or a disabled script.
    bool call(std::string_view name, const std::vector<ScriptValue>& args,
              std::vector<ScriptValue>* results = nullptr, std::string* error = nullptr);
    bool hasFunction(std::string_view name) const;

    bool disabled() const noexcept;
    unsigned failures() const noexcept;
    std::size_t memoryUsed() const noexcept;
    std::uint64_t instructionsUsed() const noexcept; // by the last load or call

    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;
};

} // namespace ge::scripting
