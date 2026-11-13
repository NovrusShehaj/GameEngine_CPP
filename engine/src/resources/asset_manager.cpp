// engine/src/resources/asset_manager.cpp (M1-12, M3-01, M3-02, M3-03)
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

bool AssetManager::makeRoom(std::size_t capacity)
{
    if (m_textures.size() >= capacity || m_shaders.size() >= capacity ||
        m_gltfs.size() >= capacity) {
        collectExpired();
    }
    return m_textures.size() < capacity && m_shaders.size() < capacity && m_gltfs.size() < capacity;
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
        // Hardened uncompressed TGA decoder (M1-12, M1-19).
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

    std::string error;
    auto asset = render::GltfImporter::loadFromAsset(m_device, path, options, &error);
    if (!asset) {
        GE_LOG_ERROR("AssetManager: glTF load failed (" << error << "): " << path);
        return nullptr;
    }
    m_gltfs[path] = asset;
    return asset;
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
}

} // namespace ge

#endif // !GE_HEADLESS
