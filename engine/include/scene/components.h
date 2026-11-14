// engine/include/scene/components.h
// Built-in data components that scenes, prefabs and levels serialize (M4-04, M4-06).
//
// Every type here is plain data with no GPU, window or audio-device handles, so
// levels load identically in the windowed client, the editor, the cooker, and
// the headless dedicated server (D-10). Render-side state that holds GPU objects
// (`render::RenderableComponent`) is derived from these at runtime and is never
// serialized.
#pragma once

#include "assets/asset_guid.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace ge
{

// Stable identity of an entity inside the document it was loaded from.
//
// A plain level/prefab entity has a one-element path `[id]`. Entities that came
// from a prefab instance are addressed through the instance: the instance root is
// `[instanceId]`, and an entity with prefab-local id `e` is `[instanceId, e]`.
// Nested prefabs extend the path (`[instanceId, nestedInstanceId, e]`). Override
// targets in documents use prefab-local paths, so this scheme is what makes
// overrides on nested prefabs addressable (see scene/scene_serializer.h).
using IdPath = std::vector<std::uint64_t>;

struct SceneEntityId {
    IdPath path;
};

// Marks the root entity of a prefab instance.
struct PrefabInstanceComponent {
    assets::AssetGuid prefab;
};

// Runtime-only entities (model node children, editor helpers). Never saved.
struct TransientComponent {
    std::uint8_t reason = 0;
};

enum class LightType : std::uint8_t { Directional = 0, Point = 1, Spot = 2 };

// Punctual light (M3-05, M3-06). Moved here from render/ in M4-04 so headless
// builds can load levels containing lights.
struct LightComponent {
    LightType type = LightType::Point;
    glm::vec3 color{1.0f, 1.0f, 1.0f};
    float intensity = 1.0f;
    float range = 15.0f;
    float innerConeRadians = glm::radians(20.0f);
    float outerConeRadians = glm::radians(35.0f);
    glm::vec3 direction{0.0f, -1.0f, 0.0f}; // used when the entity has no rotation
    bool castsShadows = false;
};

// Standalone cooked mesh plus per-submesh materials, referenced by GUID.
struct MeshRendererComponent {
    assets::AssetGuid mesh;
    std::vector<assets::AssetGuid> materials;
    bool castsShadows = true;
    bool visible = true;
};

// Places a cooked glTF/GLB model (AssetType::Scene). Its node hierarchy is
// spawned beneath this entity as transient children when the model is ready.
struct ModelComponent {
    assets::AssetGuid model;
    bool castsShadows = true;
    bool visible = true;
};

// Transient child spawned from a model node.
struct ModelNodeComponent {
    assets::AssetGuid model;
    std::uint32_t nodeIndex = 0;
    std::int32_t meshIndex = -1;
};

struct CameraComponent {
    float fovDegrees = 60.0f;
    float nearPlane = 0.1f;
    float farPlane = 500.0f;
    bool primary = true;
};

// Engine-provided behaviour so play-in-editor has something to simulate before
// gameplay modules arrive in M5 (D-11).
struct RotatorComponent {
    glm::vec3 axis{0.0f, 1.0f, 0.0f};
    float degreesPerSecond = 45.0f;
};

// Level-authoring markers (M4-06), consumed by gameplay in M5/M6.
struct SpawnPointComponent {
    std::int32_t team = 0;
    std::string tag;
};

struct TriggerVolumeComponent {
    glm::vec3 halfExtents{1.0f, 1.0f, 1.0f};
    std::string tag;
};

// Audio playback request (M4-04 upgrade target for legacy `audio =` nodes;
// played by the M5 audio system).
struct AudioEmitterComponent {
    assets::AssetGuid clip;
    float volume = 1.0f;
    bool loop = false;
    bool playOnStart = true;
};

enum class ColliderShape : std::uint8_t {
    Box = 0,
    Sphere = 1,
    Capsule = 2,
    ConvexHull = 3,
    TriangleMesh = 4,
};

// Collision authoring data (M4-06). Primitive shapes are fully described here.
// ConvexHull/TriangleMesh reference geometry that the cooker's collision bake
// hook processed (`bakedSource` + `bakedShapeIndex` into that asset's baked
// shapes). The physics system that consumes it arrives in M5 (Jolt).
struct ColliderComponent {
    ColliderShape shape = ColliderShape::Box;
    glm::vec3 center{0.0f, 0.0f, 0.0f};
    glm::vec3 halfExtents{0.5f, 0.5f, 0.5f};
    float radius = 0.5f;
    float halfHeight = 0.5f;
    std::uint32_t layer = 0;
    bool isStatic = true;
    bool isTrigger = false;
    assets::AssetGuid bakedSource;
    std::int32_t bakedShapeIndex = -1;
};

enum class NavAreaKind : std::uint8_t { Walkable = 0, Obstacle = 1, Ignore = 2 };

// Navigation authoring data (M4-06), consumed by the M7 nav-mesh baker.
struct NavAreaComponent {
    NavAreaKind kind = NavAreaKind::Walkable;
    std::uint32_t areaId = 0;
};

} // namespace ge
