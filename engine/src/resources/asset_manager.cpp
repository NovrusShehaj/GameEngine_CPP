// engine/src/resources/asset_manager.cpp (M1-12, M3-01..03, M4-02)
#include "resources/asset_manager.h"

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0

#include "core/asset_path.h"
#include "core/log.h"
#include "resources/tga_decoder.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <utility>
#include <vector>

namespace ge
{

namespace
{

bool readFileBounded(const std::filesystem::path& path, std::size_t maxBytes,
                     std::vector<std::uint8_t>& out)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        GE_LOG_ERROR("AssetManager: cannot open file: " << path.string());
        return false;
    }

    const std::streamoff size = file.tellg();
    if (size < 0) {
        GE_LOG_ERROR("AssetManager: cannot determine size of: " << path.string());
        return false;
    }
    if (static_cast<std::uintmax_t>(size) > maxBytes) {
        GE_LOG_ERROR("AssetManager: file exceeds size limit (" << maxBytes
                                                               << " bytes): " << path.string());
        return false;
    }

    out.resize(static_cast<std::size_t>(size));
    file.seekg(0, std::ios::beg);
    if (!out.empty()) {
        file.read(reinterpret_cast<char*>(out.data()), size);
        if (file.gcount() != size) {
            GE_LOG_ERROR("AssetManager: short read: " << path.string());
            return false;
        }
    }
    return true;
}

std::string lowercaseExtension(const std::filesystem::path& p)
{
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

} // namespace

AssetManager::AssetManager(rhi::IDevice& device) : m_device(device), m_shaderSystem(device) {}

bool AssetManager::setCookCacheRoot(const std::filesystem::path& cookCacheRoot,
                                    std::string* outError)
{
    m_cookCache.setCacheRoot(cookCacheRoot);
    return m_cookCache.loadManifest(outError);
}

bool AssetManager::makeRoom(std::size_t capacity)
{
    if (m_textures.size() >= capacity || m_shaders.size() >= capacity ||
        m_gltfs.size() >= capacity || m_meshes.size() >= capacity ||
        m_materials.size() >= capacity || m_audios.size() >= capacity) {
        collectExpired();
    }
    return m_textures.size() < capacity && m_shaders.size() < capacity &&
           m_gltfs.size() < capacity && m_meshes.size() < capacity &&
           m_materials.size() < capacity && m_audios.size() < capacity;
}

bool AssetManager::resolveCookedBinaryPath(const assets::AssetGuid& guid,
                                           assets::AssetType expectedType,
                                           std::filesystem::path& outPath) const
{
    if (!guid.valid() || m_cookCache.cacheRoot().empty()) {
        return false;
    }
    if (const assets::CookCacheEntry* entry = m_cookCache.findEntry(guid)) {
        if (entry->assetType != expectedType) {
            return false;
        }
        const std::filesystem::path p = m_cookCache.cacheRoot() / entry->cookedRelativePath;
        std::error_code ec;
        if (std::filesystem::exists(p, ec)) {
            outPath = p;
            return true;
        }
    }
    const std::filesystem::path fallback = m_cookCache.cookedFilePath(guid, expectedType);
    std::error_code ec;
    if (std::filesystem::exists(fallback, ec)) {
        outPath = fallback;
        return true;
    }
    return false;
}

bool AssetManager::resolveCookedBinaryByLogicalPath(const std::string& path,
                                                    assets::AssetType expectedType,
                                                    std::filesystem::path& outPath) const
{
    if (!m_cookCache.cacheRoot().empty()) {
        if (const assets::CookCacheEntry* entry = m_cookCache.findByLogicalPath(path)) {
            if (entry->assetType == expectedType) {
                const std::filesystem::path p = m_cookCache.cacheRoot() / entry->cookedRelativePath;
                std::error_code ec;
                if (std::filesystem::exists(p, ec)) {
                    outPath = p;
                    return true;
                }
            }
        }
    }
    std::filesystem::path resolved;
    if (AssetRoot::resolve(path, resolved)) {
        if (lowercaseExtension(resolved) == assets::cookedExtensionForType(expectedType)) {
            outPath = std::move(resolved);
            return true;
        }
    }
    return false;
}

std::shared_ptr<rhi::ITexture> AssetManager::loadTexture(const std::string& path,
                                                         render::TextureColorSpace colorSpace)
{
    const std::string cacheKey = path + "#" + std::to_string(static_cast<unsigned int>(colorSpace));
    if (const auto existing = m_textures.find(cacheKey); existing != m_textures.end()) {
        if (auto locked = existing->second.lock()) {
            return locked;
        }
    }
    if (!makeRoom(kMaxCachedAssets)) {
        GE_LOG_ERROR("AssetManager: texture cache limit reached ("
                     << kMaxCachedAssets << " live entries); refusing " << path);
        return nullptr;
    }

    // Cooked-first lookup if cook cache or explicit `.getex` path is used (D-12)
    std::filesystem::path cookedPath;
    if (resolveCookedBinaryByLogicalPath(path, assets::AssetType::Texture, cookedPath)) {
        std::vector<std::uint8_t> cookedBytes;
        if (!readFileBounded(cookedPath, kMaxCookedAssetBytes, cookedBytes)) {
            return nullptr;
        }
        assets::CookedTextureData cookedTex{};
        std::string err;
        if (!assets::CookedTextureData::deserialize(cookedBytes, cookedTex, &err)) {
            GE_LOG_ERROR("AssetManager: cooked texture rejected (" << err << "): " << path);
            return nullptr;
        }
        auto tex = assets::createRuntimeTextureFromCooked(m_device, cookedTex);
        if (!tex) {
            GE_LOG_ERROR("AssetManager: failed to create RHI texture from cooked " << path);
            return nullptr;
        }
        m_textures[cacheKey] = tex;
        return tex;
    }

    std::filesystem::path resolved;
    if (!AssetRoot::resolve(path, resolved)) {
        return nullptr;
    }

    std::vector<std::uint8_t> bytes;
    if (!readFileBounded(resolved, kMaxTextureFileBytes, bytes)) {
        return nullptr;
    }

    const std::string ext = lowercaseExtension(resolved);
    std::shared_ptr<rhi::ITexture> texture;

    if (ext == ".tga") {
        TgaImage image;
        std::string error;
        if (!decodeTga(bytes.data(), bytes.size(), image, error)) {
            GE_LOG_ERROR("AssetManager: TGA rejected (" << error << "): " << path);
            return nullptr;
        }
        try {
            const std::uint32_t mips = render::computeMipCount(image.width, image.height);
            rhi::TextureDesc desc;
            desc.dimension = rhi::TextureDimension::Tex2D;
            desc.format = (colorSpace == render::TextureColorSpace::SrgbColor)
                              ? rhi::TextureFormat::SRGB8_ALPHA8
                              : rhi::TextureFormat::RGBA8_UNORM;
            desc.width = image.width;
            desc.height = image.height;
            desc.mipLevels = mips;
            desc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
            desc.debugName = path;
            texture = m_device.createTexture(desc, image.pixels.data(), image.pixels.size());
            if (mips > 1u) {
                texture->generateMipmaps();
            }
        } catch (const std::exception& err) {
            GE_LOG_ERROR("AssetManager: TGA upload failed for " << path << ": " << err.what());
            return nullptr;
        }
    } else if (ext == ".ktx2") {
        std::string error;
        texture = render::loadKtx2FromMemory(m_device, bytes.data(), bytes.size(), colorSpace, path,
                                             &error);
        if (!texture) {
            GE_LOG_ERROR("AssetManager: KTX2 rejected (" << error << "): " << path);
            return nullptr;
        }
    } else {
        std::string error;
        const bool srgb = (colorSpace == render::TextureColorSpace::SrgbColor);
        texture = render::loadImageTextureFromMemory(m_device, bytes.data(), bytes.size(), srgb,
                                                     true, path, &error);
        if (!texture) {
            GE_LOG_ERROR("AssetManager: image rejected (" << error << "): " << path);
            return nullptr;
        }
    }

    m_textures[cacheKey] = texture;
    GE_LOG_INFO("AssetManager: loaded texture " << path << " (" << texture->width() << 'x'
                                                << texture->height() << ')');
    return texture;
}

std::shared_ptr<render::ShaderVariant>
AssetManager::loadShader(const std::string& vertPath, const std::string& fragPath,
                         const render::ShaderPermutationSet& permutations)
{
    const std::string key = vertPath + "|" + fragPath + "|" + permutations.canonicalKey();
    if (const auto existing = m_shaders.find(key); existing != m_shaders.end()) {
        if (auto locked = existing->second.lock()) {
            return locked;
        }
    }
    if (!makeRoom(kMaxCachedAssets)) {
        GE_LOG_ERROR("AssetManager: shader cache limit reached; refusing " << key);
        return nullptr;
    }

    std::filesystem::path cookedPath;
    if (resolveCookedBinaryByLogicalPath(vertPath, assets::AssetType::Shader, cookedPath)) {
        auto variant = loadCookedShader(vertPath, permutations);
        if (variant) {
            m_shaders[key] = variant;
            return variant;
        }
    }

    try {
        auto variant = m_shaderSystem.loadGraphics(vertPath, fragPath, permutations);
        m_shaders[key] = variant;
        GE_LOG_INFO("AssetManager: loaded shader " << key);
        return variant;
    } catch (const std::exception& err) {
        GE_LOG_ERROR("AssetManager: shader load failed for " << key << ": " << err.what());
        return nullptr;
    }
}

std::shared_ptr<render::GltfSceneAsset>
AssetManager::loadGltf(const std::string& path, const render::GltfImportOptions& options)
{
    if (const auto existing = m_gltfs.find(path); existing != m_gltfs.end()) {
        if (auto locked = existing->second.lock()) {
            return locked;
        }
    }
    if (!makeRoom(kMaxCachedAssets)) {
        GE_LOG_ERROR("AssetManager: glTF cache limit reached; refusing " << path);
        return nullptr;
    }

    std::filesystem::path cookedPath;
    if (resolveCookedBinaryByLogicalPath(path, assets::AssetType::Scene, cookedPath)) {
        return loadCookedScene(path);
    }

    std::string error;
    auto asset = render::GltfImporter::loadFromAsset(m_device, path, options, &error);
    if (!asset) {
        GE_LOG_ERROR("AssetManager: glTF load failed (" << error << "): " << path);
        return nullptr;
    }
    m_gltfs[path] = asset;
    return asset;
}

std::shared_ptr<render::Mesh> AssetManager::loadCookedMesh(const assets::AssetGuid& guid)
{
    const std::string key = "guid:" + guid.toString();
    if (const auto it = m_meshes.find(key); it != m_meshes.end()) {
        if (auto locked = it->second.lock()) {
            return locked;
        }
    }
    if (!makeRoom(kMaxCachedAssets)) {
        return nullptr;
    }
    std::filesystem::path cookedPath;
    if (!resolveCookedBinaryPath(guid, assets::AssetType::Mesh, cookedPath)) {
        GE_LOG_ERROR("AssetManager: cooked mesh GUID not found: " << guid.toString());
        return nullptr;
    }
    std::vector<std::uint8_t> bytes;
    if (!readFileBounded(cookedPath, kMaxCookedAssetBytes, bytes)) {
        return nullptr;
    }
    assets::CookedMeshData data{};
    std::string err;
    if (!assets::CookedMeshData::deserialize(bytes, data, &err)) {
        GE_LOG_ERROR("AssetManager: cooked mesh rejected (" << err << "): " << guid.toString());
        return nullptr;
    }
    auto mesh = assets::createRuntimeMeshFromCooked(m_device, data);
    if (mesh) {
        m_meshes[key] = mesh;
    }
    return mesh;
}

std::shared_ptr<render::Mesh> AssetManager::loadCookedMesh(const std::string& path)
{
    if (const auto it = m_meshes.find(path); it != m_meshes.end()) {
        if (auto locked = it->second.lock()) {
            return locked;
        }
    }
    if (!makeRoom(kMaxCachedAssets)) {
        return nullptr;
    }
    std::filesystem::path cookedPath;
    if (!resolveCookedBinaryByLogicalPath(path, assets::AssetType::Mesh, cookedPath)) {
        GE_LOG_ERROR("AssetManager: cooked mesh path not found: " << path);
        return nullptr;
    }
    std::vector<std::uint8_t> bytes;
    if (!readFileBounded(cookedPath, kMaxCookedAssetBytes, bytes)) {
        return nullptr;
    }
    assets::CookedMeshData data{};
    std::string err;
    if (!assets::CookedMeshData::deserialize(bytes, data, &err)) {
        GE_LOG_ERROR("AssetManager: cooked mesh rejected (" << err << "): " << path);
        return nullptr;
    }
    auto mesh = assets::createRuntimeMeshFromCooked(m_device, data);
    if (mesh) {
        m_meshes[path] = mesh;
    }
    return mesh;
}

std::shared_ptr<rhi::ITexture> AssetManager::loadCookedTexture(const assets::AssetGuid& guid)
{
    const std::string key = "guid:" + guid.toString();
    if (const auto it = m_textures.find(key); it != m_textures.end()) {
        if (auto locked = it->second.lock()) {
            return locked;
        }
    }
    if (!makeRoom(kMaxCachedAssets)) {
        return nullptr;
    }
    std::filesystem::path cookedPath;
    if (!resolveCookedBinaryPath(guid, assets::AssetType::Texture, cookedPath)) {
        GE_LOG_ERROR("AssetManager: cooked texture GUID not found: " << guid.toString());
        return nullptr;
    }
    std::vector<std::uint8_t> bytes;
    if (!readFileBounded(cookedPath, kMaxCookedAssetBytes, bytes)) {
        return nullptr;
    }
    assets::CookedTextureData data{};
    std::string err;
    if (!assets::CookedTextureData::deserialize(bytes, data, &err)) {
        GE_LOG_ERROR("AssetManager: cooked texture rejected (" << err << "): " << guid.toString());
        return nullptr;
    }
    auto tex = assets::createRuntimeTextureFromCooked(m_device, data);
    if (tex) {
        m_textures[key] = tex;
    }
    return tex;
}

std::shared_ptr<render::Material> AssetManager::loadCookedMaterial(const assets::AssetGuid& guid)
{
    const std::string key = "guid:" + guid.toString();
    if (const auto it = m_materials.find(key); it != m_materials.end()) {
        if (auto locked = it->second.lock()) {
            return locked;
        }
    }
    if (!makeRoom(kMaxCachedAssets)) {
        return nullptr;
    }
    std::filesystem::path cookedPath;
    if (!resolveCookedBinaryPath(guid, assets::AssetType::Material, cookedPath)) {
        GE_LOG_ERROR("AssetManager: cooked material GUID not found: " << guid.toString());
        return nullptr;
    }
    std::vector<std::uint8_t> bytes;
    if (!readFileBounded(cookedPath, kMaxCookedAssetBytes, bytes)) {
        return nullptr;
    }
    assets::CookedMaterialData data{};
    std::string err;
    if (!assets::CookedMaterialData::deserialize(bytes, data, &err)) {
        GE_LOG_ERROR("AssetManager: cooked material rejected (" << err << "): " << guid.toString());
        return nullptr;
    }
    auto resolver = [this](const assets::AssetGuid& texGuid, std::string_view texPath,
                           render::TextureColorSpace cs) -> std::shared_ptr<rhi::ITexture> {
        if (texGuid.valid()) {
            if (auto t = loadCookedTexture(texGuid)) {
                return t;
            }
        }
        if (!texPath.empty()) {
            return loadTexture(std::string(texPath), cs);
        }
        return nullptr;
    };
    auto mat = assets::createRuntimeMaterialFromCooked(data, resolver);
    if (mat) {
        m_materials[key] = mat;
    }
    return mat;
}

std::shared_ptr<render::Material> AssetManager::loadCookedMaterial(const std::string& path)
{
    if (const auto it = m_materials.find(path); it != m_materials.end()) {
        if (auto locked = it->second.lock()) {
            return locked;
        }
    }
    if (!makeRoom(kMaxCachedAssets)) {
        return nullptr;
    }
    std::filesystem::path cookedPath;
    if (!resolveCookedBinaryByLogicalPath(path, assets::AssetType::Material, cookedPath)) {
        GE_LOG_ERROR("AssetManager: cooked material path not found: " << path);
        return nullptr;
    }
    std::vector<std::uint8_t> bytes;
    if (!readFileBounded(cookedPath, kMaxCookedAssetBytes, bytes)) {
        return nullptr;
    }
    assets::CookedMaterialData data{};
    std::string err;
    if (!assets::CookedMaterialData::deserialize(bytes, data, &err)) {
        GE_LOG_ERROR("AssetManager: cooked material rejected (" << err << "): " << path);
        return nullptr;
    }
    auto resolver = [this](const assets::AssetGuid& texGuid, std::string_view texPath,
                           render::TextureColorSpace cs) -> std::shared_ptr<rhi::ITexture> {
        if (texGuid.valid()) {
            if (auto t = loadCookedTexture(texGuid)) {
                return t;
            }
        }
        if (!texPath.empty()) {
            return loadTexture(std::string(texPath), cs);
        }
        return nullptr;
    };
    auto mat = assets::createRuntimeMaterialFromCooked(data, resolver);
    if (mat) {
        m_materials[path] = mat;
    }
    return mat;
}

std::shared_ptr<render::ShaderVariant>
AssetManager::loadCookedShader(const assets::AssetGuid& guid,
                               const render::ShaderPermutationSet& permutations)
{
    const std::string permKey = permutations.canonicalKey();
    const std::string key = "guid:" + guid.toString() + "|" + permKey;
    if (const auto it = m_shaders.find(key); it != m_shaders.end()) {
        if (auto locked = it->second.lock()) {
            return locked;
        }
    }
    if (!makeRoom(kMaxCachedAssets)) {
        return nullptr;
    }
    std::filesystem::path cookedPath;
    if (!resolveCookedBinaryPath(guid, assets::AssetType::Shader, cookedPath)) {
        GE_LOG_ERROR("AssetManager: cooked shader GUID not found: " << guid.toString());
        return nullptr;
    }
    std::vector<std::uint8_t> bytes;
    if (!readFileBounded(cookedPath, kMaxCookedAssetBytes, bytes)) {
        return nullptr;
    }
    assets::CookedShaderData data{};
    std::string err;
    if (!assets::CookedShaderData::deserialize(bytes, data, &err)) {
        GE_LOG_ERROR("AssetManager: cooked shader rejected (" << err << "): " << guid.toString());
        return nullptr;
    }
    try {
        auto variant = assets::createRuntimeShaderFromCooked(m_device, data, permKey);
        if (variant) {
            m_shaders[key] = variant;
        }
        return variant;
    } catch (const std::exception& ex) {
        GE_LOG_ERROR("AssetManager: cooked shader compile failed: " << ex.what());
        return nullptr;
    }
}

std::shared_ptr<render::ShaderVariant>
AssetManager::loadCookedShader(const std::string& path,
                               const render::ShaderPermutationSet& permutations)
{
    const std::string permKey = permutations.canonicalKey();
    const std::string key = "cooked:" + path + "|" + permKey;
    if (const auto it = m_shaders.find(key); it != m_shaders.end()) {
        if (auto locked = it->second.lock()) {
            return locked;
        }
    }
    if (!makeRoom(kMaxCachedAssets)) {
        return nullptr;
    }
    std::filesystem::path cookedPath;
    if (!resolveCookedBinaryByLogicalPath(path, assets::AssetType::Shader, cookedPath)) {
        GE_LOG_ERROR("AssetManager: cooked shader path not found: " << path);
        return nullptr;
    }
    std::vector<std::uint8_t> bytes;
    if (!readFileBounded(cookedPath, kMaxCookedAssetBytes, bytes)) {
        return nullptr;
    }
    assets::CookedShaderData data{};
    std::string err;
    if (!assets::CookedShaderData::deserialize(bytes, data, &err)) {
        GE_LOG_ERROR("AssetManager: cooked shader rejected (" << err << "): " << path);
        return nullptr;
    }
    try {
        auto variant = assets::createRuntimeShaderFromCooked(m_device, data, permKey);
        if (variant) {
            m_shaders[key] = variant;
        }
        return variant;
    } catch (const std::exception& ex) {
        GE_LOG_ERROR("AssetManager: cooked shader compile failed: " << ex.what());
        return nullptr;
    }
}

std::shared_ptr<assets::CookedAudioData>
AssetManager::loadCookedAudio(const assets::AssetGuid& guid)
{
    const std::string key = "guid:" + guid.toString();
    if (const auto it = m_audios.find(key); it != m_audios.end()) {
        if (auto locked = it->second.lock()) {
            return locked;
        }
    }
    if (!makeRoom(kMaxCachedAssets)) {
        return nullptr;
    }
    std::filesystem::path cookedPath;
    if (!resolveCookedBinaryPath(guid, assets::AssetType::Audio, cookedPath)) {
        GE_LOG_ERROR("AssetManager: cooked audio GUID not found: " << guid.toString());
        return nullptr;
    }
    std::vector<std::uint8_t> bytes;
    if (!readFileBounded(cookedPath, kMaxCookedAssetBytes, bytes)) {
        return nullptr;
    }
    auto data = std::make_shared<assets::CookedAudioData>();
    std::string err;
    if (!assets::CookedAudioData::deserialize(bytes, *data, &err)) {
        GE_LOG_ERROR("AssetManager: cooked audio rejected (" << err << "): " << guid.toString());
        return nullptr;
    }
    m_audios[key] = data;
    return data;
}

std::shared_ptr<assets::CookedAudioData> AssetManager::loadCookedAudio(const std::string& path)
{
    if (const auto it = m_audios.find(path); it != m_audios.end()) {
        if (auto locked = it->second.lock()) {
            return locked;
        }
    }
    if (!makeRoom(kMaxCachedAssets)) {
        return nullptr;
    }
    std::filesystem::path cookedPath;
    if (!resolveCookedBinaryByLogicalPath(path, assets::AssetType::Audio, cookedPath)) {
        GE_LOG_ERROR("AssetManager: cooked audio path not found: " << path);
        return nullptr;
    }
    std::vector<std::uint8_t> bytes;
    if (!readFileBounded(cookedPath, kMaxCookedAssetBytes, bytes)) {
        return nullptr;
    }
    auto data = std::make_shared<assets::CookedAudioData>();
    std::string err;
    if (!assets::CookedAudioData::deserialize(bytes, *data, &err)) {
        GE_LOG_ERROR("AssetManager: cooked audio rejected (" << err << "): " << path);
        return nullptr;
    }
    m_audios[path] = data;
    return data;
}

std::shared_ptr<render::GltfSceneAsset> AssetManager::loadCookedScene(const assets::AssetGuid& guid)
{
    const std::string key = "guid:" + guid.toString();
    if (const auto it = m_gltfs.find(key); it != m_gltfs.end()) {
        if (auto locked = it->second.lock()) {
            return locked;
        }
    }
    if (!makeRoom(kMaxCachedAssets)) {
        return nullptr;
    }
    std::filesystem::path cookedPath;
    if (!resolveCookedBinaryPath(guid, assets::AssetType::Scene, cookedPath)) {
        GE_LOG_ERROR("AssetManager: cooked scene GUID not found: " << guid.toString());
        return nullptr;
    }
    std::vector<std::uint8_t> bytes;
    if (!readFileBounded(cookedPath, kMaxCookedAssetBytes, bytes)) {
        return nullptr;
    }
    assets::CookedSceneData data{};
    std::string err;
    if (!assets::CookedSceneData::deserialize(bytes, data, &err)) {
        GE_LOG_ERROR("AssetManager: cooked scene rejected (" << err << "): " << guid.toString());
        return nullptr;
    }
    auto resolver = [this](const assets::AssetGuid& texGuid, std::string_view texPath,
                           render::TextureColorSpace cs) -> std::shared_ptr<rhi::ITexture> {
        if (texGuid.valid()) {
            if (auto t = loadCookedTexture(texGuid)) {
                return t;
            }
        }
        if (!texPath.empty()) {
            return loadTexture(std::string(texPath), cs);
        }
        return nullptr;
    };
    auto sceneAsset = assets::createRuntimeSceneAssetFromCooked(m_device, data, resolver);
    if (sceneAsset) {
        m_gltfs[key] = sceneAsset;
    }
    return sceneAsset;
}

std::shared_ptr<render::GltfSceneAsset> AssetManager::loadCookedScene(const std::string& path)
{
    const std::string key = "cooked_scene:" + path;
    if (const auto it = m_gltfs.find(key); it != m_gltfs.end()) {
        if (auto locked = it->second.lock()) {
            return locked;
        }
    }
    if (!makeRoom(kMaxCachedAssets)) {
        return nullptr;
    }
    std::filesystem::path cookedPath;
    if (!resolveCookedBinaryByLogicalPath(path, assets::AssetType::Scene, cookedPath)) {
        GE_LOG_ERROR("AssetManager: cooked scene path not found: " << path);
        return nullptr;
    }
    std::vector<std::uint8_t> bytes;
    if (!readFileBounded(cookedPath, kMaxCookedAssetBytes, bytes)) {
        return nullptr;
    }
    assets::CookedSceneData data{};
    std::string err;
    if (!assets::CookedSceneData::deserialize(bytes, data, &err)) {
        GE_LOG_ERROR("AssetManager: cooked scene rejected (" << err << "): " << path);
        return nullptr;
    }
    auto resolver = [this](const assets::AssetGuid& texGuid, std::string_view texPath,
                           render::TextureColorSpace cs) -> std::shared_ptr<rhi::ITexture> {
        if (texGuid.valid()) {
            if (auto t = loadCookedTexture(texGuid)) {
                return t;
            }
        }
        if (!texPath.empty()) {
            return loadTexture(std::string(texPath), cs);
        }
        return nullptr;
    };
    auto sceneAsset = assets::createRuntimeSceneAssetFromCooked(m_device, data, resolver);
    if (sceneAsset) {
        m_gltfs[key] = sceneAsset;
        m_gltfs[path] = sceneAsset;
    }
    return sceneAsset;
}

void AssetManager::collectExpired()
{
    for (auto it = m_textures.begin(); it != m_textures.end();) {
        it = it->second.expired() ? m_textures.erase(it) : std::next(it);
    }
    for (auto it = m_shaders.begin(); it != m_shaders.end();) {
        it = it->second.expired() ? m_shaders.erase(it) : std::next(it);
    }
    for (auto it = m_gltfs.begin(); it != m_gltfs.end();) {
        it = it->second.expired() ? m_gltfs.erase(it) : std::next(it);
    }
    for (auto it = m_meshes.begin(); it != m_meshes.end();) {
        it = it->second.expired() ? m_meshes.erase(it) : std::next(it);
    }
    for (auto it = m_materials.begin(); it != m_materials.end();) {
        it = it->second.expired() ? m_materials.erase(it) : std::next(it);
    }
    for (auto it = m_audios.begin(); it != m_audios.end();) {
        it = it->second.expired() ? m_audios.erase(it) : std::next(it);
    }
}

} // namespace ge

#endif // !GE_HEADLESS
