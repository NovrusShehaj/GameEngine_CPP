// engine/src/gameplay/game_module.cpp
// Hot-reloadable game modules (M5-08, D-11).
#include "gameplay/game_module.h"

#include "core/log.h"

#include <algorithm>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace ge::gameplay
{
namespace
{

void* openLibrary(const std::filesystem::path& path, std::string& outError)
{
#if defined(_WIN32)
    HMODULE handle = LoadLibraryW(path.wstring().c_str());
    if (handle == nullptr) {
        outError = "LoadLibrary failed for '" + path.string() + "'";
    }
    return static_cast<void*>(handle);
#else
    // RTLD_NOW resolves every symbol at load time, so a module with a missing
    // dependency fails here rather than at the first call.
    void* handle = dlopen(path.string().c_str(), RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr) {
        const char* error = dlerror();
        outError = error != nullptr ? error : "dlopen failed";
    }
    return handle;
#endif
}

void closeLibrary(void* handle)
{
    if (handle == nullptr) {
        return;
    }
#if defined(_WIN32)
    FreeLibrary(static_cast<HMODULE>(handle));
#else
    dlclose(handle);
#endif
}

void* findSymbol(void* handle, const char* name)
{
    if (handle == nullptr) {
        return nullptr;
    }
#if defined(_WIN32)
    return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(handle), name));
#else
    return dlsym(handle, name);
#endif
}

} // namespace

GameModuleHost::GameModuleHost() = default;

GameModuleHost::~GameModuleHost()
{
    unload();
}

bool GameModuleHost::load(const std::filesystem::path& libraryPath, bool preserveState)
{
    // Carry the current module's state across before tearing it down.
    std::vector<std::uint8_t> carried;
    if (preserveState && m_module != nullptr) {
        carried = m_module->saveState();
    }

    unload();

    std::string error;
    void* library = openLibrary(libraryPath, error);
    if (library == nullptr) {
        m_lastError = error;
        GE_LOG_ERROR("GameModuleHost: " << error);
        return false;
    }

    // Check the ABI before calling anything else: a mismatched module's factory
    // may have a different signature, and calling it would be undefined.
    auto abiVersion = reinterpret_cast<AbiVersionFn>(findSymbol(library, "geGameModuleAbiVersion"));
    if (abiVersion == nullptr) {
        m_lastError =
            "module '" + libraryPath.string() + "' does not export geGameModuleAbiVersion";
        closeLibrary(library);
        GE_LOG_ERROR("GameModuleHost: " << m_lastError);
        return false;
    }
    const std::uint32_t version = abiVersion();
    if (version != kGameModuleAbiVersion) {
        m_lastError = "module ABI version " + std::to_string(version) + " does not match " +
                      std::to_string(kGameModuleAbiVersion);
        closeLibrary(library);
        GE_LOG_ERROR("GameModuleHost: " << m_lastError);
        return false;
    }

    auto create = reinterpret_cast<CreateModuleFn>(findSymbol(library, "geCreateGameModule"));
    auto destroy = reinterpret_cast<DestroyModuleFn>(findSymbol(library, "geDestroyGameModule"));
    if (create == nullptr || destroy == nullptr) {
        m_lastError = "module '" + libraryPath.string() +
                      "' is missing geCreateGameModule or geDestroyGameModule";
        closeLibrary(library);
        GE_LOG_ERROR("GameModuleHost: " << m_lastError);
        return false;
    }

    GameModule* module = create();
    if (module == nullptr) {
        m_lastError = "module factory returned null";
        closeLibrary(library);
        GE_LOG_ERROR("GameModuleHost: " << m_lastError);
        return false;
    }

    m_library = library;
    m_module = module;
    m_destroy = destroy;
    m_path = libraryPath;
    m_moduleAbiVersion = version;
    m_carriedState = std::move(carried);
    ++m_loadCount;

    if (!m_carriedState.empty()) {
        module->restoreState(m_carriedState);
    }
    return true;
}

void GameModuleHost::unload()
{
    if (m_module != nullptr) {
        m_module->onUnload();
        if (m_destroy != nullptr) {
            m_destroy(m_module);
        }
        m_module = nullptr;
    }
    if (m_library != nullptr) {
        closeLibrary(m_library);
        m_library = nullptr;
    }
    m_destroy = nullptr;
    m_moduleAbiVersion = 0;
}

bool GameModuleHost::reload()
{
    if (m_path.empty()) {
        m_lastError = "no module path to reload";
        return false;
    }
    return load(m_path, true);
}

// ---------------------------------------------------------------------------
// Static host
// ---------------------------------------------------------------------------
StaticGameModuleHost::StaticGameModuleHost(std::unique_ptr<GameModule> module)
    : m_module(std::move(module))
{
}

StaticGameModuleHost::~StaticGameModuleHost()
{
    if (m_module) {
        m_module->onUnload();
    }
}

} // namespace ge::gameplay
