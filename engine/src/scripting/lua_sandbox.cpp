// engine/src/scripting/lua_sandbox.cpp
// M8-07: the Lua sandbox (see scripting/lua_sandbox.h).
//
// Lua is compiled as C++ (engine/CMakeLists.txt), so lua_error throws a C++
// exception and unwinds the host frames between here and the script.
#include "scripting/lua_sandbox.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <vector>

#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

namespace ge::scripting
{

struct LuaSandbox::Impl {
    SandboxLimits limits;
    lua_State* state = nullptr;
    std::size_t used = 0;
    std::uint64_t budget = 0;
    std::uint64_t executed = 0;
    bool overBudget = false;      // instruction or time budget spent: the call must end
    bool memoryExhausted = false; // an allocation hit the ceiling
    bool metering = false;        // inside a load or call
    std::chrono::steady_clock::time_point deadline;
    unsigned failures = 0;
    // Append-only: a closure a mod kept still points at its function after
    // the host registers the same name again.
    std::vector<std::unique_ptr<HostFunction>> functions;

    void beginRun()
    {
        budget = limits.instructionsPerCall;
        executed = 0;
        overBudget = false;
        memoryExhausted = false;
        metering = true;
        deadline = std::chrono::steady_clock::now() +
                   std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                       std::chrono::duration<double>(limits.secondsPerCall));
    }
    void endRun()
    {
        metering = false;
    }
};

namespace
{

constexpr int kHookInterval = 100; // instructions between budget and clock checks
constexpr int kMaxArguments = 16;
// The most elements one table.move, table.insert or table.remove may touch:
// each loops in C, where neither the instruction hook nor (moving nils) the
// memory ceiling sees the work.
constexpr lua_Integer kMaxShifted = 1048576;
// The registry key of the `game` table, so the host reaches it without
// looking `game` up in _G, which a mod may have replaced.
const char kGameTableKey = 0;

LuaSandbox::Impl* implOf(lua_State* L)
{
    return *static_cast<LuaSandbox::Impl**>(lua_getextraspace(L));
}

void* allocate(void* userData, void* block, std::size_t oldSize, std::size_t newSize)
{
    auto* self = static_cast<LuaSandbox::Impl*>(userData);
    // For a new block Lua passes the object type in oldSize, not a size.
    const std::size_t previous = block != nullptr ? oldSize : 0;
    if (newSize == 0) {
        std::free(block); // NOLINT(cppcoreguidelines-owning-memory): Lua's allocator contract
        self->used -= previous;
        return nullptr;
    }
    if (newSize > previous && self->used - previous + newSize > self->limits.memoryBytes) {
        self->memoryExhausted = true;
        return nullptr; // Lua raises a memory error
    }
    if (self->metering && newSize > previous) {
        if (newSize > self->limits.maxAllocationBytes) {
            self->memoryExhausted = true;
            return nullptr;
        }
        // Allocation is work the instruction count does not see.
        self->executed += (newSize - previous) / 64;
        if (self->executed > self->budget) {
            self->overBudget = true;
            return nullptr;
        }
    }
    void* grown = std::realloc(block, newSize); // NOLINT(cppcoreguidelines-owning-memory)
    if (grown != nullptr) {
        self->used = self->used - previous + newSize;
    }
    return grown;
}

void countHook(lua_State* L, lua_Debug* /*ar*/)
{
    LuaSandbox::Impl* self = implOf(L);
    self->executed += kHookInterval;
    if (self->executed > self->budget) {
        self->overBudget = true;
        luaL_error(L, "instruction budget exceeded");
    }
    if (std::chrono::steady_clock::now() > self->deadline) {
        self->overBudget = true;
        luaL_error(L, "time budget exceeded");
    }
}

// pcall that cannot swallow an exhausted budget or memory ceiling.
int safePcall(lua_State* L)
{
    luaL_checkany(L, 1);
    const int status = lua_pcall(L, lua_gettop(L) - 1, LUA_MULTRET, 0);
    const LuaSandbox::Impl* self = implOf(L);
    if (self->overBudget || self->memoryExhausted) {
        return lua_error(L); // re-raise the error object on the stack
    }
    lua_pushboolean(L, status == LUA_OK);
    lua_insert(L, 1);
    return lua_gettop(L);
}

// string.find with plain (non-pattern) matching only.
int plainFind(lua_State* L)
{
    const int top = lua_gettop(L);
    luaL_checkstring(L, 1);
    luaL_checkstring(L, 2);
    lua_pushvalue(L, lua_upvalueindex(1)); // the original string.find
    lua_pushvalue(L, 1);
    lua_pushvalue(L, 2);
    if (top >= 3 && !lua_isnil(L, 3)) {
        lua_pushinteger(L, luaL_checkinteger(L, 3));
    } else {
        lua_pushinteger(L, 1);
    }
    lua_pushboolean(L, 1); // plain
    lua_call(L, 4, LUA_MULTRET);
    return lua_gettop(L) - top;
}

// setmetatable that refuses __gc. Lua 5.4 runs __gc metamethods with debug
// hooks disabled, so a finalizer would escape the instruction budget and could
// hang the host when the state collects or closes. An object is only marked
// for finalization if its metatable has __gc when setmetatable runs, scripts
// cannot create userdata, and debug.setmetatable is absent, so this closes it.
int safeSetmetatable(lua_State* L)
{
    if (lua_type(L, 2) == LUA_TTABLE) {
        // __len is refused too, though it is not what bounds table.insert and
        // table.remove: a metatable stays mutable after this call, so a mod
        // can add __len later. boundedInsert and boundedRemove cap the loop.
        for (const char* field : {"__gc", "__len"}) {
            lua_pushstring(L, field);
            if (lua_rawget(L, 2) != LUA_TNIL) {
                return luaL_error(L, "%s metamethods are not allowed in mods", field);
            }
            lua_pop(L, 1);
        }
    }
    lua_pushvalue(L, lua_upvalueindex(1)); // the original setmetatable
    lua_insert(L, 1);
    lua_call(L, lua_gettop(L) - 1, 1);
    return 1;
}

// string.rep, refusing work the C loop would do outside the budget: Lua's own
// length check never fires when the string and separator are both empty, so
// rep("", 1e15) loops 1e15 times in C. Results larger than the memory ceiling
// are refused before any allocation.
int boundedRep(lua_State* L)
{
    std::size_t length = 0;
    std::size_t separator = 0;
    luaL_checklstring(L, 1, &length);
    const lua_Integer count = luaL_checkinteger(L, 2);
    luaL_optlstring(L, 3, "", &separator);
    if (count <= 0 || (length == 0 && separator == 0)) {
        lua_pushliteral(L, "");
        return 1;
    }
    const double total = static_cast<double>(count) * static_cast<double>(length) +
                         static_cast<double>(count - 1) * static_cast<double>(separator);
    if (total > static_cast<double>(implOf(L)->limits.memoryBytes)) {
        return luaL_error(L, "string.rep result exceeds the mod memory limit");
    }
    lua_pushvalue(L, lua_upvalueindex(1)); // the original string.rep
    lua_insert(L, 1);
    lua_call(L, lua_gettop(L) - 1, 1);
    return 1;
}

// table.move over at most 2^20 elements: it loops in C over a script-chosen
// range, and moving nils allocates nothing, so neither the instruction budget
// nor the memory ceiling would stop table.move({}, 1, 1e15, 2).
int boundedMove(lua_State* L)
{
    const lua_Integer first = luaL_checkinteger(L, 2);
    const lua_Integer last = luaL_checkinteger(L, 3);
    if (last >= first && (first <= 0 ? last >= first + kMaxShifted : last - first >= kMaxShifted)) {
        return luaL_error(L, "table.move range exceeds 1048576 elements in mods");
    }
    lua_pushvalue(L, lua_upvalueindex(1)); // the original table.move
    lua_insert(L, 1);
    lua_call(L, lua_gettop(L) - 1, 1);
    return 1;
}

// True when shifting the elements between `low` and `high` is more work than
// one call may do in C.
bool tooManyShifted(lua_Integer low, lua_Integer high)
{
    return high > low && static_cast<lua_Unsigned>(high) - static_cast<lua_Unsigned>(low) >
                             static_cast<lua_Unsigned>(kMaxShifted);
}

// table.insert and table.remove, as Lua 5.4 implements them but with the
// shift loop bounded. Lua's own loop runs in C over #t, and a __len metamethod
// can make #t 1e15: setmetatable refuses __len, but a mod can add it to the
// metatable afterwards. The length is read once (a __len that changes its
// answer between two reads cannot get past the check), and a shift over more
// than kMaxShifted elements is refused.
int boundedInsert(lua_State* L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    // The first empty slot, wrapping like Lua's luaL_intop.
    const auto end = static_cast<lua_Integer>(static_cast<lua_Unsigned>(luaL_len(L, 1)) + 1u);
    lua_Integer position = end;
    switch (lua_gettop(L)) {
    case 2:
        break;
    case 3:
        position = luaL_checkinteger(L, 2);
        luaL_argcheck(L, static_cast<lua_Unsigned>(position) - 1u < static_cast<lua_Unsigned>(end),
                      2, "position out of bounds");
        if (tooManyShifted(position, end)) {
            return luaL_error(L, "table.insert would shift more than 1048576 elements in mods");
        }
        for (lua_Integer i = end; i > position; --i) {
            lua_geti(L, 1, i - 1);
            lua_seti(L, 1, i);
        }
        break;
    default:
        return luaL_error(L, "wrong number of arguments to 'insert'");
    }
    lua_seti(L, 1, position); // the value, on top
    return 0;
}

int boundedRemove(lua_State* L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    const lua_Integer size = luaL_len(L, 1);
    lua_Integer position = luaL_optinteger(L, 2, size);
    if (position != size) {
        luaL_argcheck(L,
                      static_cast<lua_Unsigned>(position) - 1u <= static_cast<lua_Unsigned>(size),
                      2, "position out of bounds");
    }
    if (tooManyShifted(position, size)) {
        return luaL_error(L, "table.remove would shift more than 1048576 elements in mods");
    }
    lua_geti(L, 1, position); // the result
    for (; position < size; ++position) {
        lua_geti(L, 1, position + 1);
        lua_seti(L, 1, position);
    }
    lua_pushnil(L);
    lua_seti(L, 1, position);
    return 1;
}

void pushValue(lua_State* L, const ScriptValue& v)
{
    if (std::holds_alternative<bool>(v)) {
        lua_pushboolean(L, std::get<bool>(v) ? 1 : 0);
    } else if (std::holds_alternative<double>(v)) {
        lua_pushnumber(L, std::get<double>(v));
    } else if (std::holds_alternative<std::string>(v)) {
        const std::string& s = std::get<std::string>(v);
        lua_pushlstring(L, s.data(), s.size());
    } else {
        lua_pushnil(L);
    }
}

// The trampoline behind every game.<name> closure.
int callHost(lua_State* L)
{
    auto* function = static_cast<LuaSandbox::HostFunction*>(lua_touserdata(L, lua_upvalueindex(1)));
    const char* name = lua_tostring(L, lua_upvalueindex(2));
    const LuaSandbox::Impl* self = implOf(L);
    const int count = lua_gettop(L);
    if (count > kMaxArguments) {
        return luaL_error(L, "game.%s: too many arguments", name);
    }
    std::vector<ScriptValue> args;
    args.reserve(static_cast<std::size_t>(count));
    for (int i = 1; i <= count; ++i) {
        switch (lua_type(L, i)) {
        case LUA_TNIL:
            args.emplace_back(std::monostate{});
            break;
        case LUA_TBOOLEAN:
            args.emplace_back(lua_toboolean(L, i) != 0);
            break;
        case LUA_TNUMBER:
            args.emplace_back(static_cast<double>(lua_tonumber(L, i)));
            break;
        case LUA_TSTRING: {
            std::size_t length = 0;
            const char* text = lua_tolstring(L, i, &length);
            if (length > self->limits.maxStringArgument) {
                return luaL_error(L, "game.%s: argument %d is too long", name, i);
            }
            args.emplace_back(std::string(text, length));
            break;
        }
        default:
            return luaL_error(L, "game.%s: argument %d must be nil, boolean, number or string",
                              name, i);
        }
    }
    std::vector<ScriptValue> results;
    std::string failure;
    try {
        results = (*function)(args);
    } catch (const std::exception& e) {
        failure = e.what();
    }
    if (!failure.empty()) {
        lua_pushfstring(L, "game.%s: %s", name, failure.c_str());
        return lua_error(L);
    }
    if (results.size() > static_cast<std::size_t>(kMaxArguments)) {
        results.resize(kMaxArguments);
    }
    luaL_checkstack(L, static_cast<int>(results.size()), "host results");
    for (const ScriptValue& v : results) {
        pushValue(L, v);
    }
    return static_cast<int>(results.size());
}

// The error a failed run reports: an allocation the budget refused surfaces
// in Lua as "not enough memory", which would mislead.
std::string runError(const LuaSandbox::Impl& impl, std::string text)
{
    if (impl.overBudget && text.find("budget") == std::string::npos) {
        return "instruction budget exceeded (allocation)";
    }
    if (impl.memoryExhausted && text.find("memory") == std::string::npos) {
        return "memory limit exceeded: " + text;
    }
    return text;
}

std::string errorText(lua_State* L, int index)
{
    if (const char* text = lua_tostring(L, index)) {
        return text;
    }
    return std::string("(error object is a ") + luaL_typename(L, index) + ")";
}

// The host's own work on the state runs under lua_pcall, through the
// functions below, and reads globals raw. A mod can give _G (or `game`) a
// metatable, and lua_getglobal would run its __index (and lua_setfield its
// __newindex) outside any protected call: an error there reaches Lua's panic
// handler, which aborts the dedicated server. Pushing a name or an argument
// can also raise a memory error once the state is at its ceiling.

// Pushes the global `name` without running any metamethod.
void pushRawGlobal(lua_State* L, const std::string& name)
{
    lua_pushglobaltable(L);
    lua_pushlstring(L, name.data(), name.size());
    lua_rawget(L, -2);
    lua_remove(L, -2);
}

struct CallFrame {
    const std::string* name = nullptr;
    const std::vector<ScriptValue>* args = nullptr;
    bool found = false;
};

// The callback lookup, its arguments and the call itself.
int protectedCall(lua_State* L)
{
    auto* frame = static_cast<CallFrame*>(lua_touserdata(L, 1));
    lua_settop(L, 0);
    pushRawGlobal(L, *frame->name);
    if (!lua_isfunction(L, 1)) {
        return 0;
    }
    frame->found = true;
    const int count = static_cast<int>(frame->args->size());
    luaL_checkstack(L, count, "callback arguments");
    for (const ScriptValue& v : *frame->args) {
        pushValue(L, v);
    }
    lua_call(L, count, LUA_MULTRET);
    return lua_gettop(L);
}

int protectedHasFunction(lua_State* L)
{
    const auto* name = static_cast<const std::string*>(lua_touserdata(L, 1));
    pushRawGlobal(L, *name);
    lua_pushboolean(L, lua_isfunction(L, -1));
    return 1;
}

struct Registration {
    const std::string* name = nullptr;
    LuaSandbox::HostFunction* function = nullptr;
};

int protectedRegister(lua_State* L)
{
    const auto* registration = static_cast<const Registration*>(lua_touserdata(L, 1));
    lua_rawgetp(L, LUA_REGISTRYINDEX, &kGameTableKey);
    lua_pushlstring(L, registration->name->data(), registration->name->size());
    lua_pushlightuserdata(L, registration->function);
    lua_pushvalue(L, -2);
    lua_pushcclosure(L, callHost, 2);
    lua_rawset(L, -3);
    return 0;
}

} // namespace

LuaSandbox::LuaSandbox(SandboxLimits limits) : m_impl(std::make_unique<Impl>())
{
    m_impl->limits = limits;
    lua_State* L = lua_newstate(allocate, m_impl.get());
    if (L == nullptr) {
        throw std::runtime_error("cannot create a Lua state");
    }
    m_impl->state = L;
    *static_cast<Impl**>(lua_getextraspace(L)) = m_impl.get();

    // Only these libraries are compiled into the engine at all.
    luaL_requiref(L, LUA_GNAME, luaopen_base, 1);
    luaL_requiref(L, LUA_STRLIBNAME, luaopen_string, 1);
    luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 1);
    luaL_requiref(L, LUA_MATHLIBNAME, luaopen_math, 1);
    luaL_requiref(L, LUA_UTF8LIBNAME, luaopen_utf8, 1);
    lua_pop(L, 5);

    // Remove what reaches outside the state or escapes the limits.
    for (const char* name : {"dofile", "loadfile", "load", "collectgarbage", "xpcall", "print"}) {
        lua_pushnil(L);
        lua_setglobal(L, name);
    }
    lua_pushcfunction(L, safePcall);
    lua_setglobal(L, "pcall");
    lua_getglobal(L, "setmetatable");
    lua_pushcclosure(L, safeSetmetatable, 1);
    lua_setglobal(L, "setmetatable");
    lua_getglobal(L, LUA_STRLIBNAME);
    for (const char* name : {"dump", "match", "gmatch", "gsub"}) {
        lua_pushnil(L);
        lua_setfield(L, -2, name);
    }
    lua_getfield(L, -1, "find");
    lua_pushcclosure(L, plainFind, 1);
    lua_setfield(L, -2, "find");
    lua_getfield(L, -1, "rep");
    lua_pushcclosure(L, boundedRep, 1);
    lua_setfield(L, -2, "rep");
    lua_pop(L, 1);

    lua_getglobal(L, LUA_TABLIBNAME);
    lua_getfield(L, -1, "move");
    lua_pushcclosure(L, boundedMove, 1);
    lua_setfield(L, -2, "move");
    lua_pushcfunction(L, boundedInsert);
    lua_setfield(L, -2, "insert");
    lua_pushcfunction(L, boundedRemove);
    lua_setfield(L, -2, "remove");
    lua_pop(L, 1);

    lua_newtable(L);
    lua_pushvalue(L, -1);
    lua_rawsetp(L, LUA_REGISTRYINDEX, &kGameTableKey);
    lua_setglobal(L, "game");
    lua_sethook(L, countHook, LUA_MASKCOUNT, kHookInterval);
}

LuaSandbox::~LuaSandbox()
{
    if (m_impl->state != nullptr) {
        // Finalizers run at close; they get one more budget, not unlimited time.
        m_impl->beginRun();
        lua_close(m_impl->state);
    }
}

void LuaSandbox::registerFunction(const std::string& name, HostFunction function)
{
    lua_State* L = m_impl->state;
    m_impl->functions.push_back(std::make_unique<HostFunction>(std::move(function)));
    Registration registration{&name, m_impl->functions.back().get()};
    lua_pushcfunction(L, protectedRegister);
    lua_pushlightuserdata(L, &registration);
    if (lua_pcall(L, 1, 0, 0) != LUA_OK) {
        std::string why = errorText(L, -1);
        lua_pop(L, 1);
        throw std::runtime_error("cannot register game." + name + ": " + why);
    }
}

bool LuaSandbox::load(std::string_view chunkName, std::string_view source, std::string* error)
{
    auto fail = [&](std::string why) {
        ++m_impl->failures;
        if (error != nullptr) {
            *error = std::move(why);
        }
        return false;
    };
    if (disabled()) {
        return fail("script disabled after repeated failures");
    }
    if (source.size() > m_impl->limits.maxSourceBytes) {
        return fail("script source is too large");
    }
    lua_State* L = m_impl->state;
    const std::string name = "=" + std::string(chunkName.substr(0, 60));
    m_impl->beginRun();
    // "t": text only, never precompiled bytecode.
    if (luaL_loadbufferx(L, source.data(), source.size(), name.c_str(), "t") != LUA_OK) {
        std::string why = runError(*m_impl, errorText(L, -1));
        lua_pop(L, 1);
        m_impl->endRun();
        return fail(why);
    }
    if (lua_pcall(L, 0, 0, 0) != LUA_OK) {
        std::string why = runError(*m_impl, errorText(L, -1));
        lua_pop(L, 1);
        m_impl->endRun();
        lua_gc(L, LUA_GCCOLLECT);
        return fail(why);
    }
    m_impl->endRun();
    return true;
}

bool LuaSandbox::hasFunction(std::string_view name) const
{
    lua_State* L = m_impl->state;
    std::string callback(name);
    lua_pushcfunction(L, protectedHasFunction);
    lua_pushlightuserdata(L, &callback);
    const bool found = lua_pcall(L, 1, 1, 0) == LUA_OK && lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return found;
}

bool LuaSandbox::call(std::string_view name, const std::vector<ScriptValue>& args,
                      std::vector<ScriptValue>* results, std::string* error)
{
    if (results != nullptr) {
        results->clear();
    }
    if (disabled()) {
        if (error != nullptr) {
            *error = "script disabled after repeated failures";
        }
        return false;
    }
    lua_State* L = m_impl->state;
    const int base = lua_gettop(L);
    if (args.size() > static_cast<std::size_t>(kMaxArguments)) {
        if (error != nullptr) {
            *error = "too many arguments";
        }
        return false;
    }
    const std::string callback(name);
    CallFrame frame;
    frame.name = &callback;
    frame.args = &args;
    lua_pushcfunction(L, protectedCall);
    lua_pushlightuserdata(L, &frame);
    m_impl->beginRun();
    if (lua_pcall(L, 1, LUA_MULTRET, 0) != LUA_OK) {
        ++m_impl->failures;
        if (error != nullptr) {
            *error = runError(*m_impl, errorText(L, -1));
        }
        lua_settop(L, base);
        m_impl->endRun();
        lua_gc(L, LUA_GCCOLLECT);
        return false;
    }
    m_impl->endRun();
    if (!frame.found) {
        lua_settop(L, base);
        return true; // a mod need not define every callback
    }
    if (results != nullptr) {
        for (int i = base + 1; i <= lua_gettop(L) && results->size() < 16; ++i) {
            switch (lua_type(L, i)) {
            case LUA_TBOOLEAN:
                results->emplace_back(lua_toboolean(L, i) != 0);
                break;
            case LUA_TNUMBER:
                results->emplace_back(static_cast<double>(lua_tonumber(L, i)));
                break;
            case LUA_TSTRING: {
                std::size_t length = 0;
                const char* text = lua_tolstring(L, i, &length);
                results->emplace_back(std::string(text, length));
                break;
            }
            default:
                results->emplace_back(std::monostate{});
                break;
            }
        }
    }
    lua_settop(L, base);
    return true;
}

bool LuaSandbox::disabled() const noexcept
{
    return m_impl->failures >= m_impl->limits.maxFailures;
}

unsigned LuaSandbox::failures() const noexcept
{
    return m_impl->failures;
}

std::size_t LuaSandbox::memoryUsed() const noexcept
{
    return m_impl->used;
}

std::uint64_t LuaSandbox::instructionsUsed() const noexcept
{
    return m_impl->executed;
}

} // namespace ge::scripting
