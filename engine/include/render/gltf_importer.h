// engine/include/render/gltf_importer.h
// M3-03 glTF 2.0 / GLB Scene, Mesh, Material, and Light importer powered by
// fastgltf, stb_image, Basis/KTX2, and MikkTSpace.
#pragma once

#include "core/Scene.h"
#include "render/material.h"
#include "render/mesh.h"
#include "rhi/rhi_device.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace ge::render
{

// ECS component attached to renderable entities in ge::Scene.
struct RenderableComponent {
    std::shared_ptr<Mesh> mesh;
    std::vector<std::shared_ptr<Material>> materials; // indexed by SubMesh::materialIndex
    bool castsShadows = true;
    bool visible = true;
};

enum class LightType : std::uint8_t { Directional = 0, Point = 1, Spot = 2 };

// ECS component attached to light entities in ge::Scene (M3-05, M3-06).
struct LightComponent {
    LightType type = LightType::Point;
    glm::vec3 color{1.0f, 1.0f, 1.0f};
    float intensity = 1.0f;
    float range = 15.0f;
    float innerConeRadians = glm::radians(20.0f);
    float outerConeRadians = glm::radians(35.0f);
    glm::vec3 direction{0.0f, -1.0f, 0.0f}; // used when entity has no rotation override
    bool castsShadows = false;
};

struct GltfNodeTemplate {
    std::string name;
    int parentIndex = -1;
    glm::dvec3 translation{0.0, 0.0, 0.0};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f, 1.0f, 1.0f};
    int meshIndex = -1;
    int lightIndex = -1;
};

struct GltfImportOptions {
    bool generateAutoLods = false;
    bool compressTexturesBC7BC5 = false;
};

struct GltfSceneAsset {
    std::vector<std::shared_ptr<rhi::ITexture>> textures;
    std::vector<std::shared_ptr<Material>> materials;
    std::vector<std::shared_ptr<Mesh>> meshes;
    std::vector<std::vector<std::shared_ptr<Material>>> meshMaterialBindings;
    std::vector<LightComponent> lights;
    std::vector<GltfNodeTemplate> nodes;
    AABB sceneBounds{};

    // Instantiates the imported hierarchy into `scene`, returning the created entities.
    std::vector<Entity> instantiateInto(Scene& scene,
                                        const WorldPosition& rootOffset = WorldPosition(0.0),
                                        float uniformScale = 1.0f) const;
};

class GltfImporter
{
public:
    // Loads a .gltf or .glb file resolved inside AssetRoot.
    static std::shared_ptr<GltfSceneAsset> loadFromAsset(rhi::IDevice& device,
                                                         const std::string& assetRelativePath,
                                                         const GltfImportOptions& options = {},
                                                         std::string* outError = nullptr);

    // Loads a .gltf or .glb file from an explicit filesystem path (used by
    // external test assets such as Khronos Sponza and tools).
    static std::shared_ptr<GltfSceneAsset> loadFromFile(rhi::IDevice& device,
                                                        const std::filesystem::path& filePath,
                                                        const GltfImportOptions& options = {},
                                                        std::string* outError = nullptr);
};

} // namespace ge::render
