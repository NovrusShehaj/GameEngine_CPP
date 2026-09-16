// engine/include/resources/asset_manager.h
// AssetManager (PR-12): bounded, string-keyed caches for the two M1 resource
// types (Texture2D, Shader). Defined policy:
//  - loadTexture/loadShader return the cached instance for repeated keys
//    (no implicit duplicate loads); the cache holds only weak ownership, so a
//    texture unreferenced by the caller is released exactly once.
//  - Failures return nullptr and log a diagnostic (deterministic error mode);
//    they never throw across the API.
//  - Textures are limited to Texture2D::kMaxDimension per side (PR-20 bound).
#pragma once

#include "graphics/Shader.h"
#include "graphics/Texture2D.h"

#include <cstddef>
#include <memory>
#include <string>
#include <unordered_map>

namespace ge {

class AssetManager {
public:
    AssetManager() = default;

    // Cache capacity bound (PR-12/PR-19): loading past this many distinct
    // assets returns nullptr with a diagnostic instead of growing unbounded.
    static constexpr std::size_t kMaxCachedAssets = 256;

    std::shared_ptr<Texture2D> loadTexture(const std::string& path);
    std::shared_ptr<Shader> loadShader(const std::string& vertPath,
                                       const std::string& fragPath);

    // Number of live cache entries (for tests/diagnostics).
    std::size_t cachedTextureCount() const { return m_textures.size(); }
    std::size_t cachedShaderCount() const { return m_shaders.size(); }

    // Drops cache entries whose resource is no longer referenced elsewhere.
    void collectExpired();

private:
    std::unordered_map<std::string, std::weak_ptr<Texture2D>> m_textures;
    std::unordered_map<std::string, std::weak_ptr<Shader>> m_shaders;
};

} // namespace ge
