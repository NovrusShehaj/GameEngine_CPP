// engine/src/resources/asset_manager.cpp (PR-12/20)
#include "resources/asset_manager.h"
#include "core/log.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <vector>

namespace ge {

namespace {
// Minimal, hardened uncompressed TGA loader (PR-20): fixed header layout,
// strict size checks, and no dynamic allocation before validation. Supported
// input is the 32-bit uncompressed RGBA variant the demo assets use.
bool readUncompressedTGA(const std::string& path, std::uint32_t& width,
                         std::uint32_t& height, std::vector<std::uint8_t>& pixels) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        GE_LOG_ERROR("AssetManager: cannot open texture file: " << path);
        return false;
    }

    unsigned char header[18] = {};
    file.read(reinterpret_cast<char*>(header), sizeof(header));
    if (file.gcount() != sizeof(header)) {
        GE_LOG_ERROR("AssetManager: truncated TGA header: " << path);
        return false;
    }

    const std::uint8_t idLength = header[0];
    const std::uint8_t imageType = header[2];
    const std::uint16_t bitsPerPixel = static_cast<std::uint16_t>(header[16]) |
                                       (static_cast<std::uint16_t>(header[17]) << 8);
    const std::uint16_t tgaWidth = static_cast<std::uint16_t>(header[12]) |
                                   (static_cast<std::uint16_t>(header[13]) << 8);
    const std::uint16_t tgaHeight = static_cast<std::uint16_t>(header[14]) |
                                    (static_cast<std::uint16_t>(header[15]) << 8);

    if (imageType != 2) { // 2 = uncompressed true-color
        GE_LOG_ERROR("AssetManager: unsupported TGA type " << static_cast<int>(imageType)
                                                           << ": " << path);
        return false;
    }
    if (bitsPerPixel != 32) {
        GE_LOG_ERROR("AssetManager: unsupported TGA bpp "
                     << bitsPerPixel << " (need 32): " << path);
        return false;
    }
    if (tgaWidth == 0 || tgaHeight == 0 ||
        tgaWidth > static_cast<std::uint16_t>(Texture2D::kMaxDimension) ||
        tgaHeight > static_cast<std::uint16_t>(Texture2D::kMaxDimension)) {
        GE_LOG_ERROR("AssetManager: TGA dimensions out of bounds: " << path);
        return false;
    }

    file.seekg(idLength, std::ios::cur); // skip image id
    const std::size_t pixelCount =
        static_cast<std::size_t>(tgaWidth) * static_cast<std::size_t>(tgaHeight);
    pixels.resize(pixelCount * Texture2D::kBytesPerPixel);
    file.read(reinterpret_cast<char*>(pixels.data()),
              static_cast<std::streamsize>(pixels.size()));
    if (static_cast<std::size_t>(file.gcount()) != pixels.size()) {
        GE_LOG_ERROR("AssetManager: truncated TGA pixel data: " << path);
        return false;
    }

    width = tgaWidth;
    height = tgaHeight;
    // TGA stores BGRA; swap to RGBA in place.
    for (std::size_t i = 0; i < pixels.size(); i += Texture2D::kBytesPerPixel) {
        std::swap(pixels[i], pixels[i + 2]);
    }
    return true;
}

std::string readFileText(const std::string& path, bool& ok) {
    std::ifstream file(path);
    if (!file) {
        ok = false;
        return {};
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    ok = true;
    return buffer.str();
}
} // namespace

std::shared_ptr<Texture2D> AssetManager::loadTexture(const std::string& path) {
    if (auto existing = m_textures.find(path); existing != m_textures.end()) {
        if (auto locked = existing->second.lock()) {
            return locked; // cache hit (PR-12: no duplicate loads)
        }
    }
    if (m_textures.size() >= kMaxCachedAssets) {
        GE_LOG_ERROR("AssetManager: texture cache limit reached ("
                     << kMaxCachedAssets << "); refusing to load " << path);
        return nullptr;
    }

    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels;
    if (!readUncompressedTGA(path, width, height, pixels)) {
        return nullptr; // deterministic failure, already logged
    }

    try {
        auto texture = std::make_shared<Texture2D>(width, height, pixels.data());
        m_textures[path] = texture;
        GE_LOG_INFO("AssetManager: loaded texture " << path << " (" << width << 'x'
                                                    << height << ')');
        return texture;
    } catch (const std::exception& error) {
        GE_LOG_ERROR("AssetManager: texture creation failed for "
                     << path << ": " << error.what());
        return nullptr;
    }
}

std::shared_ptr<Shader> AssetManager::loadShader(const std::string& vertPath,
                                                 const std::string& fragPath) {
    const std::string key = vertPath + "|" + fragPath;
    if (auto existing = m_shaders.find(key); existing != m_shaders.end()) {
        if (auto locked = existing->second.lock()) {
            return locked;
        }
    }
    if (m_shaders.size() >= kMaxCachedAssets) {
        GE_LOG_ERROR("AssetManager: shader cache limit reached ("
                     << kMaxCachedAssets << "); refusing to load " << key);
        return nullptr;
    }

    bool vertOk = false;
    bool fragOk = false;
    const std::string vertexSource = readFileText(vertPath, vertOk);
    const std::string fragmentSource = readFileText(fragPath, fragOk);
    if (!vertOk || !fragOk) {
        GE_LOG_ERROR("AssetManager: cannot read shader files: " << vertPath << ", "
                                                                << fragPath);
        return nullptr;
    }

    try {
        auto shader = std::make_shared<Shader>(vertexSource, fragmentSource);
        m_shaders[key] = shader;
        GE_LOG_INFO("AssetManager: loaded shader " << key);
        return shader;
    } catch (const std::exception& error) {
        GE_LOG_ERROR("AssetManager: shader compilation failed for "
                     << key << ": " << error.what());
        return nullptr;
    }
}

void AssetManager::collectExpired() {
    for (auto it = m_textures.begin(); it != m_textures.end();) {
        if (it->second.expired()) {
            it = m_textures.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = m_shaders.begin(); it != m_shaders.end();) {
        if (it->second.expired()) {
            it = m_shaders.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace ge
