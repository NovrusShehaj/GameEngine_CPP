// engine/include/render/render_world.h
// M3-08 Extracted RenderWorld snapshot:
//  - Decouples simulation (`ge::Scene` / `ECSManager`) from `SceneRenderer` so
//    neither shares mutable state during culling, sorting, or command submission.
//  - Converts double-precision world positions into camera-relative single
//    precision model matrices (`D-13`) at extraction time.
#pragma once

#include "core/Scene.h"
#include "render/gltf_importer.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>

namespace ge::render
{

struct RenderCameraSnapshot {
    WorldPosition worldPosition{0.0, 0.0, 3.0};
    glm::mat4 view{1.0f};           // camera-relative view matrix
    glm::mat4 unjitteredProj{1.0f}; // unjittered perspective projection
    float fovRadians = glm::radians(60.0f);
    float aspectRatio = 16.0f / 9.0f;
    float nearZ = 0.1f;
    float farZ = 250.0f;
};

struct ExtractedDirectionalLight {
    bool active = false;
    glm::vec3 direction{-0.4f, -0.8f, -0.3f}; // direction rays travel
    glm::vec3 color{1.0f, 0.96f, 0.90f};
    float intensity = 3.5f;
    bool castsShadows = true;
};

struct ExtractedLocalLight {
    LightType type = LightType::Point;
    glm::vec3 cameraRelativePos{0.0f};
    glm::vec3 direction{0.0f, -1.0f, 0.0f};
    glm::vec3 color{1.0f};
    float intensity = 5.0f;
    float range = 12.0f;
    float innerConeRadians = glm::radians(20.0f);
    float outerConeRadians = glm::radians(35.0f);
    bool castsShadows = false;
};

struct ExtractedRenderObject {
    std::shared_ptr<Mesh> mesh;
    std::vector<std::shared_ptr<Material>> materials;
    glm::mat4 cameraRelativeModel{1.0f};
    glm::mat4 prevCameraRelativeModel{1.0f};
    glm::vec3 cameraRelativeCenter{0.0f};
    float worldBoundingRadius = 1.0f;
    bool castsShadows = true;
};

class RenderWorld
{
public:
    void clear();

    RenderCameraSnapshot camera{};
    ExtractedDirectionalLight sunLight{};
    std::vector<ExtractedLocalLight> localLights;
    std::vector<ExtractedRenderObject> objects;

    // Convenience helper to append an object from world-space double coordinates.
    void addObject(std::shared_ptr<Mesh> mesh, std::vector<std::shared_ptr<Material>> materials,
                   const glm::mat4& worldRotScaleMatrix, const WorldPosition& worldPos,
                   bool castsShadows = true);
};

class RenderWorldExtractor
{
public:
    // Extracts an immutable-for-frame `RenderWorld` snapshot from `scene`,
    // tracking previous-frame world transforms per entity for TAA motion vectors.
    void extract(Scene& scene, RenderWorld& outWorld);

private:
    struct PrevEntityTransform {
        glm::mat4 worldMatrix{1.0f};
        WorldPosition worldPos{0.0};
    };
    std::unordered_map<std::uint64_t, PrevEntityTransform> m_prevTransforms;
};

} // namespace ge::render
