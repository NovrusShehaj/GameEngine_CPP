// engine/include/scene/model_instantiation.h
// Spawns the node hierarchy of a cooked model (M4-06), headless-capable.
//
// Each node becomes an entity with Transform, Name and ModelNodeComponent, plus
// whatever the artist authored as glTF custom properties: reflected components,
// a Collider for `ge_collider` (pointing at the baked shape), a NavArea for
// `ge_nav`, and a prefab spawn request for `ge_prefab`. The render layer adds GPU
// renderables on top (render::GltfSceneAsset::instantiateInto); a dedicated
// server uses this directly with the CPU model data and gets the same colliders,
// spawn points and triggers without loading any GPU resources.
#pragma once

#include "assets/cooked_formats.h"
#include "core/Scene.h"
#include "scene/components.h"
#include "scene/reflection.h"

#include <functional>
#include <string>
#include <vector>

namespace ge::scene
{

struct ModelInstantiateOptions {
    Entity parent{};
    WorldPosition rootOffset{0.0};
    float uniformScale = 1.0f;
    bool transient = true;          // model nodes are runtime children of a Model entity
    bool includeEditorOnly = false; // keep `ge_hidden` authoring helpers
    // Called for nodes with `ge_prefab`, after the node entity exists.
    std::function<void(const assets::AssetGuid& prefab, Entity node)> spawnPrefab;
};

struct ModelInstantiateResult {
    bool ok = false;
    std::string error;
    std::vector<std::string> warnings;
    Entity groupRoot{};        // set when rootOffset/uniformScale need a group
    std::vector<Entity> nodes; // per cooked node; invalid when skipped
};

LightComponent lightFromCooked(const assets::CookedSceneLight& light);

ColliderComponent colliderFromCooked(const assets::CookedCollisionShape& shape,
                                     const assets::AssetGuid& source, std::int32_t shapeIndex);

ModelInstantiateResult instantiateModelNodes(const assets::CookedSceneData& model,
                                             const assets::AssetGuid& modelGuid, Scene& scene,
                                             const ComponentRegistry& registry,
                                             const ModelInstantiateOptions& options = {});

} // namespace ge::scene
