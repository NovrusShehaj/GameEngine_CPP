#include "resources/asset_manager.h"
#include "graphics/texture.h"
#include "graphics/mesh.h"
#include "graphics/shader.h"

std::shared_ptr<Texture> AssetManager::loadTexture(const std::string& path) {
    if (m_textures.find(path) != m_textures.end()) {
        return m_textures[path];
    }

    auto texture = std::make_shared<Texture>(path);
    m_textures[path] = texture;
    return texture;
}

std::shared_ptr<Mesh> AssetManager::loadMesh(const std::string& path) {
    // Similar implementation using Assimp for loading
}

std::shared_ptr<Shader> AssetManager::loadShader(
    const std::string& vertPath,
    const std::string& fragPath) {

    std::string key = vertPath + "|" + fragPath;
    if (m_shaders.find(key) != m_shaders.end()) {
        return m_shaders[key];
    }

    auto shader = std::make_shared<Shader>(vertPath, fragPath);
    m_shaders[key] = shader;
    return shader;
}
