// engine/src/resources/asset_manager.cpp (M1-12, PR-20)
#include "resources/asset_manager.h"
#include "core/asset_path.h"
#include "core/log.h"
#include "resources/tga_decoder.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <utility>
#include <vector>

namespace ge
{

namespace
{

// Reads a whole file with a hard size cap. Refuses a file whose reported size
// exceeds `maxBytes` before allocating, and stops reading if it grows while
// being read.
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

std::string readTextBounded(const std::filesystem::path& path, std::size_t maxBytes, bool& ok)
{
    std::vector<std::uint8_t> bytes;
    if (!readFileBounded(path, maxBytes, bytes)) {
        ok = false;
        return {};
    }
    ok = true;
    return std::string(bytes.begin(), bytes.end());
}

// Minimal, hardened uncompressed 32-bit TGA reader. The parsing itself lives in
// resources/tga_decoder.cpp so it can be fuzzed from memory (M1-19); this
// wrapper only handles file reading and size caps.
bool readUncompressedTGA(const std::filesystem::path& path, std::uint32_t& width,
                         std::uint32_t& height, std::vector<std::uint8_t>& pixels)
{
    std::vector<std::uint8_t> file;
    if (!readFileBounded(path, AssetManager::kMaxTextureFileBytes, file)) {
        return false;
    }

    TgaImage image;
    std::string error;
    if (!decodeTga(file.data(), file.size(), image, error)) {
        GE_LOG_ERROR("AssetManager: TGA rejected (" << error << "): " << path.string());
        return false;
    }

    width = image.width;
    height = image.height;
    pixels = std::move(image.pixels);
    return true;
}

} // namespace

bool AssetManager::makeRoom(std::size_t capacity)
{
    if (m_textures.size() >= capacity || m_shaders.size() >= capacity) {
        collectExpired();
    }
    return m_textures.size() < capacity && m_shaders.size() < capacity;
}

std::shared_ptr<Texture2D> AssetManager::loadTexture(const std::string& path)
{
    if (auto existing = m_textures.find(path); existing != m_textures.end()) {
        if (auto locked = existing->second.lock()) {
            return locked; // cache hit
        }
    }
    if (!makeRoom(kMaxCachedAssets)) {
        GE_LOG_ERROR("AssetManager: texture cache limit reached ("
                     << kMaxCachedAssets << " live entries); refusing " << path);
        return nullptr;
    }

    std::filesystem::path resolved;
    if (!AssetRoot::resolve(path, resolved)) {
        return nullptr; // already logged by the path policy
    }

    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels;
    if (!readUncompressedTGA(resolved, width, height, pixels)) {
        return nullptr;
    }

    try {
        auto texture = std::make_shared<Texture2D>(width, height, pixels.data());
        m_textures[path] = texture;
        GE_LOG_INFO("AssetManager: loaded texture " << path << " (" << width << 'x' << height
                                                    << ')');
        return texture;
    } catch (const std::exception& error) {
        GE_LOG_ERROR("AssetManager: texture creation failed for " << path << ": " << error.what());
        return nullptr;
    }
}

std::shared_ptr<Shader> AssetManager::loadShader(const std::string& vertPath,
                                                 const std::string& fragPath)
{
    const std::string key = vertPath + "|" + fragPath;
    if (auto existing = m_shaders.find(key); existing != m_shaders.end()) {
        if (auto locked = existing->second.lock()) {
            return locked;
        }
    }
    if (!makeRoom(kMaxCachedAssets)) {
        GE_LOG_ERROR("AssetManager: shader cache limit reached ("
                     << kMaxCachedAssets << " live entries); refusing " << key);
        return nullptr;
    }

    std::filesystem::path vertResolved;
    std::filesystem::path fragResolved;
    if (!AssetRoot::resolve(vertPath, vertResolved) ||
        !AssetRoot::resolve(fragPath, fragResolved)) {
        return nullptr;
    }

    bool vertOk = false;
    bool fragOk = false;
    const std::string vertexSource = readTextBounded(vertResolved, kMaxShaderSourceBytes, vertOk);
    const std::string fragmentSource = readTextBounded(fragResolved, kMaxShaderSourceBytes, fragOk);
    if (!vertOk || !fragOk) {
        GE_LOG_ERROR("AssetManager: cannot read shader files: " << vertPath << ", " << fragPath);
        return nullptr;
    }

    try {
        auto shader = std::make_shared<Shader>(vertexSource, fragmentSource);
        m_shaders[key] = shader;
        GE_LOG_INFO("AssetManager: loaded shader " << key);
        return shader;
    } catch (const std::exception& error) {
        GE_LOG_ERROR("AssetManager: shader compilation failed for " << key << ": " << error.what());
        return nullptr;
    }
}

void AssetManager::collectExpired()
{
    for (auto it = m_textures.begin(); it != m_textures.end();) {
        it = it->second.expired() ? m_textures.erase(it) : std::next(it);
    }
    for (auto it = m_shaders.begin(); it != m_shaders.end();) {
        it = it->second.expired() ? m_shaders.erase(it) : std::next(it);
    }
}

} // namespace ge
