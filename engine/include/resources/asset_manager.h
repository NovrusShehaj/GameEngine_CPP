// engine/include/resources/asset_manager.h
#pragma once
#include <string>
#include <unordered_map>
#include <memory>

class Texture;
class Mesh;
class Shader;

class AssetManager {
public:
    std::shared_ptr<Texture> loadTexture(const std::string& path);
    std::shared_ptr<Mesh> loadMesh(const std::string& path);
    std::shared_ptr<Shader> loadShader(const std::string& vertPath,
                                      const std::string& fragPath);

private:
    std::unordered_map<std::string, std::shared_ptr<Texture>> m_textures;
    std::unordered_map<std::string, std::shared_ptr<Mesh>> m_meshes;
    std::unordered_map<std::string, std::shared_ptr<Shader>> m_shaders;
};
