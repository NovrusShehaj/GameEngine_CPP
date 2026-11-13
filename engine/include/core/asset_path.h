// engine/include/core/asset_path.h
// Asset path policy (M1-12).
//
// Every asset load goes through an explicit root so the engine never depends on
// the process working directory, and so a path that escapes the root is
// rejected before any file is opened. This is the first line of the loader
// hardening that M4 (offline cooking) and PR-20 (adversarial loaders) build on.
//
// The root is resolved from an explicit override or, failing that, from the
// executable's location: <exe-dir>/assets. Games that install assets elsewhere
// set the environment variable documented below.
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>

namespace ge
{

class AssetRoot
{
public:
    // Overrides the discovered root. Passing an empty path clears the override
    // and falls back to discovery on the next resolve().
    static void set(const std::filesystem::path& root);
    // Current root. Discovers and caches <exe-dir>/assets on first use.
    static const std::filesystem::path& get();

    // Absolute path of the running executable (empty if it cannot be found).
    static std::filesystem::path executablePath();

    // Resolves `relative` against the root and returns a normalised absolute
    // path. Returns false when the path is empty, absolute, escapes the root
    // (`..` above the root), or resolves through a symlink outside it. Never
    // touches the filesystem beyond resolution.
    static bool resolve(const std::string& relative, std::filesystem::path& out);
};

} // namespace ge
