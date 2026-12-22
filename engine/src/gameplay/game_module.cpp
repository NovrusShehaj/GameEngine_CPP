// engine/src/gameplay/game_module.cpp
// Hot-reloadable game modules (M5-08, D-11).
#include "gameplay/game_module.h"

#include "core/log.h"

#include <algorithm>
#include <atomic>
#include <system_error>

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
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

std::uint64_t processId()
{
#if defined(_WIN32)
    return static_cast<std::uint64_t>(GetCurrentProcessId());
#else
    return static_cast<std::uint64_t>(getpid());
#endif
}

// Copies `source` to a name no earlier load in any process has used. The copy
// sits next to the original so the module's own dependencies still resolve,
// or in the temporary directory when the module directory is read-only.
std::filesystem::path makePrivateCopy(const std::filesystem::path& source, std::string& outError)
{
    static std::atomic<std::uint64_t> serial{0};
    std::error_code ec;
    if (!std::filesystem::is_regular_file(source, ec)) {
        outError = "module '" + source.string() + "' does not exist";
        return {};
    }
    const std::string name = source.stem().string() + ".live" + std::to_string(processId()) + "." +
                             std::to_string(++serial) + source.extension().string();
    std::filesystem::path copy = source.parent_path() / name;
    std::filesystem::copy_file(source, copy, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        ec.clear();
        copy = std::filesystem::temp_directory_path(ec) / name;
        if (!ec) {
            std::filesystem::copy_file(source, copy,
                                       std::filesystem::copy_options::overwrite_existing, ec);
        }
    }
    if (ec) {
        outError = "cannot copy module '" + source.string() + "': " + ec.message();
        return {};
    }
    return copy;
}

void removeFile(const std::filesystem::path& path)
{
    if (!path.empty()) {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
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
    // Open and check the replacement before touching the running module: a
    // half-written library, a link error or an ABI mismatch must leave the
    // current module running with its state.
    const auto fail = [this](std::string message) {
        m_lastError = std::move(message);
        GE_LOG_ERROR("GameModuleHost: " << m_lastError);
        return false;
    };

    std::string error;
    std::filesystem::path copy = makePrivateCopy(libraryPath, error);
    if (copy.empty()) {
        return fail(error);
    }
    void* library = openLibrary(copy, error);
    if (library == nullptr) {
        removeFile(copy);
        return fail(error);
    }
#if !defined(_WIN32)
    // The mapping outlives the file, so the copy can go now and never litters
    // the module directory, even if the process crashes.
    removeFile(copy);
    copy.clear();
#endif
    const auto reject = [&](std::string message) {
        closeLibrary(library);
        removeFile(copy);
        return fail(std::move(message));
    };

    // Check the ABI before calling anything else: a mismatched module's factory
    // may have a different signature, and calling it would be undefined.
    auto abiVersion = reinterpret_cast<AbiVersionFn>(findSymbol(library, "geGameModuleAbiVersion"));
    if (abiVersion == nullptr) {
        return reject("module '" + libraryPath.string() +
                      "' does not export geGameModuleAbiVersion");
    }
    const std::uint32_t version = abiVersion();
    if (version != kGameModuleAbiVersion) {
        return reject("module ABI version " + std::to_string(version) + " does not match " +
                      std::to_string(kGameModuleAbiVersion));
    }

    auto create = reinterpret_cast<CreateModuleFn>(findSymbol(library, "geCreateGameModule"));
    auto destroy = reinterpret_cast<DestroyModuleFn>(findSymbol(library, "geDestroyGameModule"));
    if (create == nullptr || destroy == nullptr) {
        return reject("module '" + libraryPath.string() +
                      "' is missing geCreateGameModule or geDestroyGameModule");
    }

    // Construct the new module while the old one still runs, so a factory that
    // fails leaves nothing changed. Construction must not have side effects;
    // onLoad() is where a module starts doing work.
    GameModule* module = create();
    if (module == nullptr) {
        return reject("module factory returned null");
    }

    // The replacement is good: carry the state across and swap.
    std::vector<std::uint8_t> carried;
    if (preserveState && m_module != nullptr) {
        carried = m_module->saveState();
    }
    unload();

    m_library = library;
    m_libraryCopy = std::move(copy);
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
    removeFile(m_libraryCopy);
    m_libraryCopy.clear();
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
