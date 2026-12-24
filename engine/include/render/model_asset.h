// engine/include/render/model_asset.h
// Runtime model asset (M3-03, split out of the glTF importer in M4-07).
//
// A `GltfSceneAsset` is the GPU-resident form of a cooked model (`.gescene`):
// meshes, materials, textures, lights, and the node hierarchy. The runtime only
// ever builds it from cooked data (assets/cooked_formats.h,
// createRuntimeSceneAssetFromCooked). Parsing glTF/GLB source files lives in
// the tools-only importers library (D-12, M4-07).
#pragma once

#include "assets/asset_guid.h"
#include "core/Scene.h"
#include "render/material.h"
#include "render/mesh.h"
#include "rhi/rhi_device.h"
#include "scene/components.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ge::assets
{
struct CookedSceneData;
}

namespace ge::scene
{
class ComponentRegistry;
}

namespace ge::render
{

// Light data is scene-layer data since M4-04 (headless builds load it).
using ge::LightComponent;
using ge::LightType;

// GPU draw data attached to renderable entities. Derived at runtime from
// MeshRenderer/Model components or model nodes; never serialized.
struct RenderableComponent {
    std::shared_ptr<Mesh> mesh;
    std::vector<std::shared_ptr<Material>> materials; // indexed by SubMesh::materialIndex
    bool castsShadows = true;
    bool visible = true;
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

    // CPU-side authoring data for each node when the asset came from a cooked
    // model with schema >= 2 (M4-06): extra components from glTF custom
    // properties, collider/nav flags, prefab spawns, and baked collision/nav
    // data. Vertex and texel payloads are stripped after GPU upload.
    std::shared_ptr<const assets::CookedSceneData> authoring;
    assets::AssetGuid sourceGuid{};

    // Instantiates the hierarchy into `scene`, returning the created entities.
    // When `authoring` is present and `registry` is given, node components,
    // colliders and nav areas are attached as well (see scene/model_instantiation.h).
    std::vector<Entity> instantiateInto(Scene& scene,
                                        const WorldPosition& rootOffset = WorldPosition(0.0),
                                        float uniformScale = 1.0f,
                                        const scene::ComponentRegistry* registry = nullptr) const;
};

} // namespace ge::render
