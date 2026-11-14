// tools/geeditor/include/editor/picking.h
// Viewport picking and placement ray casts (M4-05, M4-06).
//
// CPU ray casts against the same geometry the renderer draws: LOD0 of cooked
// meshes (MeshRenderer) and of cooked models' embedded meshes (model nodes),
// read straight from the cook cache. Entities without geometry (lights,
// cameras, spawn points, empties) are picked through a small icon sphere.
// Picking a transient model node selects the Model entity that spawned it.
#pragma once

#include "assets/asset_database.h"
#include "assets/asset_guid.h"
#include "assets/cooked_formats.h"
#include "core/Camera.h"
#include "core/Scene.h"
#include "scene/components.h"

#include <glm/glm.hpp>

#include <filesystem>
#include <map>
#include <memory>
#include <optional>

namespace ge::editor
{

struct Ray {
    glm::dvec3 origin{0.0};
    glm::dvec3 direction{0.0, 0.0, -1.0}; // normalized
};

// Ray through a viewport pixel (origin top-left, y down).
Ray screenRay(const Camera& camera, const glm::vec2& pixel, const glm::vec2& viewportSize);

// Projects a world point to viewport pixels (top-left origin). Returns false
// when the point is behind the camera.
bool projectToScreen(const Camera& camera, const glm::dvec3& world, const glm::vec2& viewportSize,
                     glm::vec2& outPixel);

bool rayAabb(const Ray& ray, const glm::dvec3& bmin, const glm::dvec3& bmax, double& outT);
bool rayTriangle(const Ray& ray, const glm::dvec3& a, const glm::dvec3& b, const glm::dvec3& c,
                 double& outT);
bool raySphere(const Ray& ray, const glm::dvec3& center, double radius, double& outT);
bool rayPlane(const Ray& ray, const glm::dvec3& point, const glm::dvec3& normal, double& outT);

// CPU geometry lookups, cached per GUID; reads the cook cache directly.
class PickingGeometry
{
public:
    explicit PickingGeometry(std::filesystem::path cacheRoot = {});
    void setCacheRoot(std::filesystem::path cacheRoot);
    void invalidate();

    const assets::CookedMeshLod* meshLod0(const assets::AssetGuid& mesh);
    const assets::CookedSceneData* model(const assets::AssetGuid& model);

private:
    template <typename T>
    std::shared_ptr<T> load(const assets::AssetGuid& guid, assets::AssetType type);

    std::filesystem::path m_cacheRoot;
    std::unique_ptr<assets::CookCache> m_cache;
    std::map<assets::AssetGuid, std::shared_ptr<assets::CookedMeshData>> m_meshes;
    std::map<assets::AssetGuid, std::shared_ptr<assets::CookedSceneData>> m_models;
};

struct PickHit {
    Entity entity{}; // the selectable (document) entity
    IdPath path;
    double distance = 0.0;
    glm::dvec3 point{0.0};
};

inline constexpr double kIconPickRadius = 0.35;

std::optional<PickHit> pickEntity(const Scene& scene, const Ray& ray, PickingGeometry& geometry);

// Where a placed asset should land: the first geometry hit, else the y = 0
// ground plane, else a point `fallbackDistance` along the ray.
glm::dvec3 placementPoint(const Scene& scene, const Ray& ray, PickingGeometry& geometry,
                          double fallbackDistance = 10.0);

} // namespace ge::editor
