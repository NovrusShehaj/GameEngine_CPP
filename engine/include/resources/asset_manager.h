// engine/include/resources/asset_manager.h
// AssetManager: bounded, path-checked caches for the M1 resource types.
//
// Policy (M1-12):
//  - All paths resolve against AssetRoot and must stay inside it; absolute
//    paths and traversal such as "../" are rejected before any file is opened.
//  - Repeated loads of the same key return the cached instance. The cache holds
//    weak ownership, so a resource dropped by every caller is released exactly
//    once.
//  - Expired entries are purged on a miss, so they never consume the cache
//    budget (the previous code counted them toward the limit and could refuse
//    a load while holding only dead entries).
//  - Failures return nullptr and log a diagnostic; they never throw.
//  - Shader source files are capped at kMaxShaderSourceBytes and textures at
//    Texture2D::kMaxDimension per side.
#pragma once

#include "graphics/Shader.h"
#include "graphics/Texture2D.h"

#include <cstddef>
#include <memory>
#include <string>
#include <unordered_map>

namespace ge
{

class AssetManager
{
public:
    AssetManager() = default;

    // Cache capacity bound: loading past this many *live* assets returns
    // nullptr with a diagnostic instead of growing without limit.
    static constexpr std::size_t kMaxCachedAssets = 256;
    // Shader source cap. Real shaders are a few kilobytes; 1 MiB is generous
    // and stops a pathological file from being slurped into memory.
    static constexpr std::size_t kMaxShaderSourceBytes = 1024 * 1024;
    // Texture file cap: a 4096x4096 RGBA TGA plus a header. Checked against the
    // actual file size before the pixel buffer is allocated.
    static constexpr std::size_t kMaxTextureFileBytes =
        static_cast<std::size_t>(Texture2D::kMaxDimension) * Texture2D::kMaxDimension *
            Texture2D::kBytesPerPixel +
        18;

    std::shared_ptr<Texture2D> loadTexture(const std::string& path);
    std::shared_ptr<Shader> loadShader(const std::string& vertPath, const std::string& fragPath);

    std::size_t cachedTextureCount() const
    {
        return m_textures.size();
    }
    std::size_t cachedShaderCount() const
    {
        return m_shaders.size();
    }

    // Drops cache entries whose resource is no longer referenced elsewhere.
    void collectExpired();

private:
    // Returns true when the cache has room for one more live entry, purging
    // expired entries first.
    bool makeRoom(std::size_t capacity);

    std::unordered_map<std::string, std::weak_ptr<Texture2D>> m_textures;
    std::unordered_map<std::string, std::weak_ptr<Shader>> m_shaders;
};

} // namespace ge
