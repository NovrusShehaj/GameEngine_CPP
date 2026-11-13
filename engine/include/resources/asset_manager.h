// engine/include/resources/asset_manager.h
// AssetManager: bounded, path-checked caches for RHI textures, shader variants,
// glTF 2.0 scene assets, and M4-02 versioned cooked binary assets (M1-12, M3-01..03, M4-02).
#pragma once

#include "assets/asset_database.h"
#include "assets/asset_guid.h"
#include "assets/cooked_formats.h"
#include "rhi/rhi_device.h"

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
#include "render/gltf_importer.h"
#include "render/ktx_loader.h"
#include "render/material.h"
#include "render/mesh.h"
#include "render/shader_system.h"
#endif

#include <cstddef>
#include <filesystem>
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
    static constexpr std::size_t kMaxCookedAssetBytes = 256ull * 1024ull * 1024ull;

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
    explicit AssetManager(rhi::IDevice& device);

    // Optional M4-01/M4-02 cook cache binding: when configured, GUID lookups and
    // logical asset paths resolve directly against `cook_cache.manifest` and
    // `cooked/<guid>.<ext>` versioned binaries (D-12).
    bool setCookCacheRoot(const std::filesystem::path& cookCacheRoot,
                          std::string* outError = nullptr);

    const assets::CookCache& cookCache() const noexcept
    {
        return m_cookCache;
    }

    // Source / automatic cooked-first loaders
    std::shared_ptr<rhi::ITexture>
    loadTexture(const std::string& path,
                render::TextureColorSpace colorSpace = render::TextureColorSpace::SrgbColor);

    std::shared_ptr<render::ShaderVariant>
    loadShader(const std::string& vertPath, const std::string& fragPath,
               const render::ShaderPermutationSet& permutations = {});

    std::shared_ptr<render::GltfSceneAsset> loadGltf(const std::string& path,
                                                     const render::GltfImportOptions& options = {});

    // M4-02 Direct Cooked Binary Loaders (by AssetGuid or AssetRoot/CookCache path)
    std::shared_ptr<render::Mesh> loadCookedMesh(const assets::AssetGuid& guid);
    std::shared_ptr<render::Mesh> loadCookedMesh(const std::string& path);

    std::shared_ptr<rhi::ITexture> loadCookedTexture(const assets::AssetGuid& guid);

    std::shared_ptr<render::Material> loadCookedMaterial(const assets::AssetGuid& guid);
    std::shared_ptr<render::Material> loadCookedMaterial(const std::string& path);

    std::shared_ptr<render::ShaderVariant>
    loadCookedShader(const assets::AssetGuid& guid,
                     const render::ShaderPermutationSet& permutations = {});
    std::shared_ptr<render::ShaderVariant>
    loadCookedShader(const std::string& path,
                     const render::ShaderPermutationSet& permutations = {});

    std::shared_ptr<assets::CookedAudioData> loadCookedAudio(const assets::AssetGuid& guid);
    std::shared_ptr<assets::CookedAudioData> loadCookedAudio(const std::string& path);

    std::shared_ptr<render::GltfSceneAsset> loadCookedScene(const assets::AssetGuid& guid);
    std::shared_ptr<render::GltfSceneAsset> loadCookedScene(const std::string& path);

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
    std::size_t cachedMeshCount() const noexcept
    {
        return m_meshes.size();
    }
    std::size_t cachedMaterialCount() const noexcept
    {
        return m_materials.size();
    }
    std::size_t cachedAudioCount() const noexcept
    {
        return m_audios.size();
    }

    void collectExpired();

private:
    bool makeRoom(std::size_t capacity);
    bool resolveCookedBinaryPath(const assets::AssetGuid& guid, assets::AssetType expectedType,
                                 std::filesystem::path& outPath) const;
    bool resolveCookedBinaryByLogicalPath(const std::string& path, assets::AssetType expectedType,
                                          std::filesystem::path& outPath) const;

    rhi::IDevice& m_device;
    render::ShaderSystem m_shaderSystem;
    assets::CookCache m_cookCache;
    std::unordered_map<std::string, std::weak_ptr<rhi::ITexture>> m_textures;
    std::unordered_map<std::string, std::weak_ptr<render::ShaderVariant>> m_shaders;
    std::unordered_map<std::string, std::weak_ptr<render::GltfSceneAsset>> m_gltfs;
    std::unordered_map<std::string, std::weak_ptr<render::Mesh>> m_meshes;
    std::unordered_map<std::string, std::weak_ptr<render::Material>> m_materials;
    std::unordered_map<std::string, std::weak_ptr<assets::CookedAudioData>> m_audios;
#endif
};

} // namespace ge
