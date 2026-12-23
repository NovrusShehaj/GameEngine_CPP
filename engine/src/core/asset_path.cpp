// engine/src/core/asset_path.cpp (M1-12)
#include "core/asset_path.h"
#include "core/log.h"

#include <cstdlib>
#include <system_error>
#include <vector>

#ifdef __linux__
#include <unistd.h>
#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace ge
{

namespace
{

std::filesystem::path& rootOverride()
{
    static std::filesystem::path s_root;
    return s_root;
}

std::filesystem::path& cachedRoot()
{
    static std::filesystem::path s_root;
    return s_root;
}

bool& rootResolved()
{
    static bool s_resolved = false;
    return s_resolved;
}

// True when `candidate` is `root` or lies beneath it, compared on
// lexically-normalised absolute paths. A root written with a trailing
// separator ("/opt/game/assets/") iterates with an empty last element; that
// element is not a directory name, so the comparison uses the root without
// it. Otherwise every asset under such a root was rejected as escaping it.
// (parent_path() rather than stepping the iterator back: MSVC's
// path::iterator is not a C++17 bidirectional iterator, so std::prev on it
// does not compile there.)
bool isWithin(const std::filesystem::path& root, const std::filesystem::path& candidate)
{
    const bool trailingSeparator = !root.has_filename() && root.has_relative_path();
    const std::filesystem::path base = trailingSeparator ? root.parent_path() : root;
    auto candidateIt = candidate.begin();
    for (const std::filesystem::path& part : base) {
        if (candidateIt == candidate.end() || part != *candidateIt) {
            return false;
        }
        ++candidateIt;
    }
    return true;
}

} // namespace

void AssetRoot::set(const std::filesystem::path& root)
{
    rootOverride() = root;
    rootResolved() = false;
    if (!root.empty()) {
        cachedRoot() = std::filesystem::absolute(root).lexically_normal();
        rootResolved() = true;
    }
}

std::filesystem::path AssetRoot::executablePath()
{
#if defined(__linux__)
    std::vector<char> buffer(4096);
    const ssize_t length = ::readlink("/proc/self/exe", buffer.data(), buffer.size() - 1);
    if (length <= 0) {
        return {};
    }
    buffer[static_cast<std::size_t>(length)] = '\0';
    return std::filesystem::path(buffer.data());
#elif defined(_WIN32)
    std::vector<wchar_t> buffer(4096);
    const DWORD length =
        ::GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) {
        return {};
    }
    return std::filesystem::path(std::wstring(buffer.data(), length));
#else
    return {};
#endif
}

const std::filesystem::path& AssetRoot::get()
{
    if (rootResolved()) {
        return cachedRoot();
    }

    // An explicit environment override wins so a shipped game can point at an
    // installed asset directory without recompiling.
    std::string env;
#if defined(_WIN32)
    // _dupenv_s, not getenv: MSVC deprecates getenv (C4996, an error with /WX).
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, "GAMEENGINE_ASSET_ROOT") == 0 && value != nullptr) {
        env = value;
    }
    std::free(value);
#else
    if (const char* value = std::getenv("GAMEENGINE_ASSET_ROOT"); value != nullptr) {
        env = value;
    }
#endif
    if (!env.empty()) {
        cachedRoot() = std::filesystem::absolute(env).lexically_normal();
        rootResolved() = true;
        GE_LOG_INFO("Asset root (from GAMEENGINE_ASSET_ROOT): " << cachedRoot().string());
        return cachedRoot();
    }

    const std::filesystem::path exe = executablePath();
    if (!exe.empty()) {
        cachedRoot() = (exe.parent_path() / "assets").lexically_normal();
    } else {
        // Last resort keeps a usable, still-explicit value rather than
        // silently depending on the working directory.
        cachedRoot() = std::filesystem::absolute("assets").lexically_normal();
        GE_LOG_WARN("Asset root discovery failed; falling back to " << cachedRoot().string());
    }
    rootResolved() = true;
    return cachedRoot();
}

bool AssetRoot::resolve(const std::string& relative, std::filesystem::path& out)
{
    if (relative.empty()) {
        GE_LOG_ERROR("AssetRoot: empty asset path");
        return false;
    }

    const std::filesystem::path given(relative);
    if (given.is_absolute()) {
        GE_LOG_ERROR("AssetRoot: absolute asset path rejected: " << relative);
        return false;
    }

    const std::filesystem::path root = get();
    const std::filesystem::path candidate = (root / given).lexically_normal();

    if (!isWithin(root, candidate)) {
        GE_LOG_ERROR("AssetRoot: asset path escapes the asset root: " << relative);
        return false;
    }

    // Symlinks can escape the root even when the lexical path does not. Resolve
    // the weakest link that exists and re-check. A path that does not exist yet
    // is still rejected only lexically, which is the strictest check available
    // before the open().
    std::error_code ec;
    const std::filesystem::path canonicalRoot = std::filesystem::weakly_canonical(root, ec);
    const std::filesystem::path canonicalCandidate =
        std::filesystem::weakly_canonical(candidate, ec);
    if (!ec && !canonicalRoot.empty() && !canonicalCandidate.empty() &&
        !isWithin(canonicalRoot, canonicalCandidate)) {
        GE_LOG_ERROR("AssetRoot: asset path escapes the asset root via a link: " << relative);
        return false;
    }

    out = candidate;
    return true;
}

} // namespace ge
