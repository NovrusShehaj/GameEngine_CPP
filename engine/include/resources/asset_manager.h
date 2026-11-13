// engine/include/resources/asset_manager.h
// AssetManager: bounded, path-checked caches for RHI textures, shader variants,
// and glTF 2.0 scene assets (M1-12, M3-01, M3-02, M3-03).
#pragma once

#include "rhi/rhi_device.h"

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
#include "render/gltf_importer.h"
#include "render/ktx_loader.h"
#include "render/shader_system.h"
#endif

#include <cstddef>
#include <memory>
#include <string>
#include <unordered_map>

namespace ge
{

class AssetManager
{
public:
    static constexpr std::size_t kMaxCachedAssets = 256;
    static constexpr std::size_t kMaxShaderSourceBytes = 1024 * 1024;
    static constexpr std::size_t kMaxTextureFileBytes =
        static_cast<std::size_t>(4096) * 4096 * 4 + 64;

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
    explicit AssetManager(rhi::IDevice& device);

    std::shared_ptr<rhi::ITexture>
    loadTexture(const std::string& path,
                render::TextureColorSpace colorSpace = render::TextureColorSpace::SrgbColor);

    std::shared_ptr<render::ShaderVariant>
    loadShader(const std::string& vertPath, const std::string& fragPath,
               const render::ShaderPermutationSet& permutations = {});

    std::shared_ptr<render::GltfSceneAsset> loadGltf(const std::string& path,
                                                     const render::GltfImportOptions& options = {});

    render::ShaderSystem& shaderSystem() noexcept
    {
        return m_shaderSystem;
    }

    std::size_t cachedTextureCount() const noexcept
    {
        return m_textures.size();
    }
    std::size_t cachedShaderCount() const noexcept
    {
        return m_shaders.size();
    }
    std::size_t cachedGltfCount() const noexcept
    {
        return m_gltfs.size();
    }

    void collectExpired();

private:
    bool makeRoom(std::size_t capacity);

    rhi::IDevice& m_device;
    render::ShaderSystem m_shaderSystem;
    std::unordered_map<std::string, std::weak_ptr<rhi::ITexture>> m_textures;
    std::unordered_map<std::string, std::weak_ptr<render::ShaderVariant>> m_shaders;
    std::unordered_map<std::string, std::weak_ptr<render::GltfSceneAsset>> m_gltfs;
#endif
};

} // namespace ge
