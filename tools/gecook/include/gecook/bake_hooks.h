// tools/gecook/include/gecook/bake_hooks.h
// Collision and navigation bake hooks (M4-06).
//
// The cooker calls these hooks for every collider and navigation contributor it
// finds, in glTF models (custom properties) and in levels (Collider / NavArea
// components). The M4 default hooks emit the exact inputs the planned middleware
// consumes, so M5 and M7 only swap the hook:
//   - collision: primitive parameters, a welded point cloud for convex hulls
//     (Jolt ConvexHullShapeSettings builds the hull from points), and welded
//     triangles for meshes (Jolt MeshShapeSettings);
//   - navigation: a welded triangle soup with per-triangle area ids and agent
//     settings (Recast rcRasterizeTriangles input).
// A hook's name and version are part of the artifact key of every model and
// level, so replacing a hook recooks exactly the assets it affects.
#pragma once

#include "assets/cooked_formats.h"
#include "scene/components.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>

namespace ge::cook
{

struct CollisionBakeInput {
    std::string sourceName;
    ColliderShape shape = ColliderShape::Box;
    // Authoring values, used for primitives when there is no geometry.
    glm::vec3 center{0.0f};
    glm::vec3 halfExtents{0.5f};
    float radius = 0.5f;
    float halfHeight = 0.5f;
    std::uint32_t layer = 0;
    bool isStatic = true;
    bool isTrigger = false;
    // Optional source geometry in the collider's local space.
    std::span<const glm::vec3> positions;
    std::span<const std::uint32_t> indices;
};

class ICollisionBakeHook
{
public:
    virtual ~ICollisionBakeHook() = default;
    virtual std::string_view name() const noexcept = 0;
    virtual std::uint32_t version() const noexcept = 0;
    virtual bool bake(const CollisionBakeInput& input, assets::CookedCollisionShape& output,
                      std::string* outError) = 0;
};

struct NavBakeInput {
    std::string sourceName;
    // World-space (levels) or model-space (models) triangles, one area id per
    // triangle (0 = not walkable).
    std::span<const glm::vec3> vertices;
    std::span<const std::uint32_t> indices;
    std::span<const std::uint8_t> triangleAreas;
    float agentRadius = 0.4f;
    float agentHeight = 1.8f;
    float agentMaxClimb = 0.4f;
    float agentMaxSlopeDegrees = 45.0f;
    float cellSize = 0.2f;
    float cellHeight = 0.1f;
};

class INavMeshBakeHook
{
public:
    virtual ~INavMeshBakeHook() = default;
    virtual std::string_view name() const noexcept = 0;
    virtual std::uint32_t version() const noexcept = 0;
    virtual bool bake(const NavBakeInput& input, assets::CookedNavSource& output,
                      std::string* outError) = 0;
};

// M4 default: fits primitives to geometry bounds, welds hull points and mesh
// triangles (positions quantized to 1e-5 m), drops degenerate triangles.
class DefaultCollisionBakeHook final : public ICollisionBakeHook
{
public:
    std::string_view name() const noexcept override
    {
        return "ge.default-collision";
    }
    std::uint32_t version() const noexcept override
    {
        return 1;
    }
    bool bake(const CollisionBakeInput& input, assets::CookedCollisionShape& output,
              std::string* outError) override;
};

// M4 default: welds the input soup and keeps it, with areas and agent settings,
// as Recast input. Triangles steeper than the agent's max slope are marked
// non-walkable (area 0), which is what rcMarkWalkableTriangles does.
class DefaultNavMeshBakeHook final : public INavMeshBakeHook
{
public:
    std::string_view name() const noexcept override
    {
        return "ge.default-navsource";
    }
    std::uint32_t version() const noexcept override
    {
        return 1;
    }
    bool bake(const NavBakeInput& input, assets::CookedNavSource& output,
              std::string* outError) override;
};

// Process-wide hook registration (set before cooking).
class BakeHookRegistry
{
public:
    static BakeHookRegistry& instance();

    void setCollisionHook(std::shared_ptr<ICollisionBakeHook> hook);
    void setNavMeshHook(std::shared_ptr<INavMeshBakeHook> hook);
    void resetToDefaults();

    std::shared_ptr<ICollisionBakeHook> collisionHook() const;
    std::shared_ptr<INavMeshBakeHook> navMeshHook() const;

    // "collision=<name>@<version>;nav=<name>@<version>" (artifact-key salt).
    std::string signature() const;

private:
    BakeHookRegistry();
    mutable std::mutex m_mutex;
    std::shared_ptr<ICollisionBakeHook> m_collision;
    std::shared_ptr<INavMeshBakeHook> m_nav;
};

// Welds positions (quantized to `epsilon`) and remaps indices; drops triangles
// that collapse. Exposed for tests and custom hooks.
void weldTriangles(std::span<const glm::vec3> positions, std::span<const std::uint32_t> indices,
                   float epsilon, std::vector<glm::vec3>& outPositions,
                   std::vector<std::uint32_t>& outIndices,
                   std::vector<std::uint32_t>* outKeptTriangles = nullptr);

} // namespace ge::cook
