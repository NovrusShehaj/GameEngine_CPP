// engine/include/gameplay/game_module.h
// C++ hot-reloadable game modules (M5-08, D-11).
//
// A game module is a shared library that exports a small C ABI:
//
//   extern "C" GameModule* geCreateGameModule();
//   extern "C" void geDestroyGameModule(GameModule*);
//   extern "C" std::uint32_t geGameModuleAbiVersion();
//
// The host loads it, checks the ABI version, and calls the module's hooks. On a
// source change the host unloads the old library and loads the new one, which is
// what makes gameplay iteration not require a full engine restart.
//
// The hard part of hot reload is not loading a library, it is state: a module's
// objects live in the old library's memory and cannot survive the swap. The
// contract here is that a module keeps no state across a reload except what it
// writes into the engine's ECS and into the `GameModuleState` blob the host
// hands back on reload. That is a real constraint, and it is stated here rather
// than discovered later.
#pragma once

#include "core/Scene.h"
#include "gameplay/game_mode.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ge::gameplay
{

// The ABI version. A module built against a different version is refused rather
// than loaded and crashed.
inline constexpr std::uint32_t kGameModuleAbiVersion = 1;

// The hooks a module implements. Every one has a default, so a module only
// writes what it needs.
class GameModule
{
public:
    virtual ~GameModule() = default;

    // Called once when the module is loaded, before the game mode starts.
    virtual void onLoad(Scene& scene, physics::PhysicsWorld& physics)
    {
        (void)scene;
        (void)physics;
    }
    // Called when the module is about to be unloaded. Everything the module
    // allocated must be released here; the library's memory goes away.
    virtual void onUnload() {}
    // Called after the game mode's own update.
    virtual void onUpdate(GameMode& mode, float deltaSeconds)
    {
        (void)mode;
        (void)deltaSeconds;
    }
    // Called when the engine is about to reload this module. The returned blob
    // is handed to the new instance's onReload. Keep it small and POD-like.
    virtual std::vector<std::uint8_t> saveState() const
    {
        return {};
    }
    virtual void restoreState(const std::vector<std::uint8_t>& state)
    {
        (void)state;
    }

    // The module's name, for logs.
    virtual const char* name() const
    {
        return "GameModule";
    }
};

// The exported factory type.
using CreateModuleFn = GameModule* (*)();
using DestroyModuleFn = void (*)(GameModule*);
using AbiVersionFn = std::uint32_t (*)();

// Loads and owns one module library.
class GameModuleHost
{
public:
    GameModuleHost();
    ~GameModuleHost();

    GameModuleHost(const GameModuleHost&) = delete;
    GameModuleHost& operator=(const GameModuleHost&) = delete;
    GameModuleHost(GameModuleHost&&) = delete;
    GameModuleHost& operator=(GameModuleHost&&) = delete;

    // Loads a module from a shared library, replacing any current module and
    // carrying its state across when `preserveState` is true. The new library
    // is opened and checked first: on any failure this returns false, sets
    // lastError() and leaves the current module running with its state.
    //
    // Each load opens a private copy of the library under a unique name, so a
    // rebuilt library at the same path is always the code that runs (the
    // dynamic loader would otherwise hand back the image it already has), and
    // the build can overwrite the original while it is loaded.
    bool load(const std::filesystem::path& libraryPath, bool preserveState = true);
    void unload();
    bool isLoaded() const noexcept
    {
        return m_module != nullptr;
    }
    GameModule* module() noexcept
    {
        return m_module;
    }
    const GameModule* module() const noexcept
    {
        return m_module;
    }

    // Reloads the same path. This is what a file watcher calls on a change.
    bool reload();

    // The path currently loaded.
    const std::filesystem::path& path() const noexcept
    {
        return m_path;
    }
    // The ABI version the loaded module reported.
    std::uint32_t moduleAbiVersion() const noexcept
    {
        return m_moduleAbiVersion;
    }
    // Number of successful loads, for a test to confirm a reload happened.
    std::uint64_t loadCount() const noexcept
    {
        return m_loadCount;
    }
    const std::string& lastError() const noexcept
    {
        return m_lastError;
    }
    // The state carried across the most recent reload, for inspection.
    const std::vector<std::uint8_t>& carriedState() const noexcept
    {
        return m_carriedState;
    }

private:
    void* m_library = nullptr;
    // The private copy the loaded library was opened from, when it still has
    // to be deleted after unloading (Windows cannot delete a loaded DLL).
    std::filesystem::path m_libraryCopy;
    GameModule* m_module = nullptr;
    DestroyModuleFn m_destroy = nullptr;
    std::filesystem::path m_path;
    std::uint32_t m_moduleAbiVersion = 0;
    std::uint64_t m_loadCount = 0;
    std::vector<std::uint8_t> m_carriedState;
    std::string m_lastError;
};

// A statically linked module, for a build with no shared-library support and for
// tests. It satisfies the same interface, so gameplay code does not care which
// kind it has.
class StaticGameModuleHost
{
public:
    explicit StaticGameModuleHost(std::unique_ptr<GameModule> module);
    ~StaticGameModuleHost();

    GameModule* module() noexcept
    {
        return m_module.get();
    }
    bool isLoaded() const noexcept
    {
        return m_module != nullptr;
    }

private:
    std::unique_ptr<GameModule> m_module;
};

} // namespace ge::gameplay
