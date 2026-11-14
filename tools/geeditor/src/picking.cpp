// tools/geeditor/src/picking.cpp (M4-05)
#include "editor/picking.h"

#include "assets/asset_database.h"
#include "core/Transform.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>

namespace ge::editor
{

Ray screenRay(const Camera& camera, const glm::vec2& pixel, const glm::vec2& viewportSize)
{
    const glm::vec2 size = glm::max(viewportSize, glm::vec2(1.0f));
    const float ndcX = (pixel.x / size.x) * 2.0f - 1.0f;
    const float ndcY = 1.0f - (pixel.y / size.y) * 2.0f;
    // The camera's view matrix is camera-relative (eye at the origin), so the
    // inverse view-projection yields a direction from the camera position.
    const glm::mat4 invVp = glm::inverse(camera.projectionMatrix() * camera.viewMatrix());
    const glm::vec4 nearP = invVp * glm::vec4(ndcX, ndcY, -1.0f, 1.0f);
    const glm::vec4 farP = invVp * glm::vec4(ndcX, ndcY, 1.0f, 1.0f);
    const glm::vec3 a = glm::vec3(nearP) / nearP.w;
    const glm::vec3 b = glm::vec3(farP) / farP.w;
    // Pinhole camera: every pick ray starts at the eye, so hit distances are
    // distances from the camera (not from the near plane).
    Ray r;
    r.origin = camera.position();
    r.direction = glm::normalize(glm::dvec3(b - a));
    return r;
}

bool projectToScreen(const Camera& camera, const glm::dvec3& world, const glm::vec2& viewportSize,
                     glm::vec2& outPixel)
{
    const glm::vec3 rel = camera.relativeToCamera(world);
    const glm::vec4 clip = camera.projectionMatrix() * camera.viewMatrix() * glm::vec4(rel, 1.0f);
    if (clip.w <= 1e-6f) {
        return false;
    }
    const glm::vec2 ndc = glm::vec2(clip) / clip.w;
    outPixel = glm::vec2((ndc.x * 0.5f + 0.5f) * viewportSize.x,
                         (1.0f - (ndc.y * 0.5f + 0.5f)) * viewportSize.y);
    return true;
}

bool rayAabb(const Ray& ray, const glm::dvec3& bmin, const glm::dvec3& bmax, double& outT)
{
    double tmin = 0.0;
    double tmax = std::numeric_limits<double>::max();
    for (int i = 0; i < 3; ++i) {
        if (std::abs(ray.direction[i]) < 1e-12) {
            if (ray.origin[i] < bmin[i] || ray.origin[i] > bmax[i]) {
                return false;
            }
            continue;
        }
        const double inv = 1.0 / ray.direction[i];
        double t0 = (bmin[i] - ray.origin[i]) * inv;
        double t1 = (bmax[i] - ray.origin[i]) * inv;
        if (t0 > t1) {
            std::swap(t0, t1);
        }
        tmin = std::max(tmin, t0);
        tmax = std::min(tmax, t1);
        if (tmin > tmax) {
            return false;
        }
    }
    outT = tmin;
    return true;
}

bool rayTriangle(const Ray& ray, const glm::dvec3& a, const glm::dvec3& b, const glm::dvec3& c,
                 double& outT)
{
    // Moller-Trumbore, double-sided.
    const glm::dvec3 e1 = b - a;
    const glm::dvec3 e2 = c - a;
    const glm::dvec3 p = glm::cross(ray.direction, e2);
    const double det = glm::dot(e1, p);
    if (std::abs(det) < 1e-14) {
        return false;
    }
    const double inv = 1.0 / det;
    const glm::dvec3 s = ray.origin - a;
    const double u = glm::dot(s, p) * inv;
    if (u < 0.0 || u > 1.0) {
        return false;
    }
    const glm::dvec3 q = glm::cross(s, e1);
    const double v = glm::dot(ray.direction, q) * inv;
    if (v < 0.0 || u + v > 1.0) {
        return false;
    }
    const double t = glm::dot(e2, q) * inv;
    if (t <= 1e-9) {
        return false;
    }
    outT = t;
    return true;
}

bool raySphere(const Ray& ray, const glm::dvec3& center, double radius, double& outT)
{
    const glm::dvec3 oc = ray.origin - center;
    const double b = glm::dot(oc, ray.direction);
    const double c = glm::dot(oc, oc) - radius * radius;
    const double disc = b * b - c;
    if (disc < 0.0) {
        return false;
    }
    const double sq = std::sqrt(disc);
    double t = -b - sq;
    if (t < 0.0) {
        t = -b + sq;
    }
    if (t < 0.0) {
        return false;
    }
    outT = t;
    return true;
}

bool rayPlane(const Ray& ray, const glm::dvec3& point, const glm::dvec3& normal, double& outT)
{
    const double denom = glm::dot(normal, ray.direction);
    if (std::abs(denom) < 1e-12) {
        return false;
    }
    const double t = glm::dot(point - ray.origin, normal) / denom;
    if (t < 0.0) {
        return false;
    }
    outT = t;
    return true;
}

// ===========================================================================
// PickingGeometry
// ===========================================================================

PickingGeometry::PickingGeometry(std::filesystem::path cacheRoot)
{
    setCacheRoot(std::move(cacheRoot));
}

void PickingGeometry::setCacheRoot(std::filesystem::path cacheRoot)
{
    m_cacheRoot = std::move(cacheRoot);
    invalidate();
}

void PickingGeometry::invalidate()
{
    m_meshes.clear();
    m_models.clear();
    m_cache.reset();
}

template <typename T>
std::shared_ptr<T> PickingGeometry::load(const assets::AssetGuid& guid, assets::AssetType type)
{
    if (m_cacheRoot.empty() || !guid.valid()) {
        return nullptr;
    }
    if (!m_cache) {
        m_cache = std::make_unique<assets::CookCache>(m_cacheRoot);
        m_cache->loadManifest(nullptr);
    }
    const assets::CookCacheEntry* e = m_cache->findEntry(guid);
    if (e == nullptr || e->assetType != type) {
        return nullptr;
    }
    std::ifstream f(m_cacheRoot / e->cookedRelativePath, std::ios::binary);
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(f)),
                                    std::istreambuf_iterator<char>());
    auto out = std::make_shared<T>();
    if (!T::deserialize(bytes, *out)) {
        return nullptr;
    }
    return out;
}

const assets::CookedMeshLod* PickingGeometry::meshLod0(const assets::AssetGuid& mesh)
{
    auto it = m_meshes.find(mesh);
    if (it == m_meshes.end()) {
        it = m_meshes.emplace(mesh, load<assets::CookedMeshData>(mesh, assets::AssetType::Mesh))
                 .first;
    }
    return it->second && !it->second->lods.empty() ? &it->second->lods.front() : nullptr;
}

const assets::CookedSceneData* PickingGeometry::model(const assets::AssetGuid& model)
{
    auto it = m_models.find(model);
    if (it == m_models.end()) {
        it = m_models.emplace(model, load<assets::CookedSceneData>(model, assets::AssetType::Scene))
                 .first;
    }
    return it->second.get();
}

// ===========================================================================
// Picking
// ===========================================================================

namespace
{

// Ray against one LOD in the entity's world space.
bool rayLod(const Ray& ray, const assets::CookedMeshLod& lod, const glm::dvec3& worldPos,
            const glm::dmat3& worldRs, double& outT)
{
    // Ray into the mesh's local frame (cheap rejection on local bounds).
    const glm::dmat3 inv = glm::inverse(worldRs);
    Ray local;
    local.origin = inv * (ray.origin - worldPos);
    local.direction = inv * ray.direction;
    const double scale = glm::length(local.direction);
    if (scale < 1e-12) {
        return false;
    }
    local.direction /= scale;
    glm::dvec3 bmin(std::numeric_limits<double>::max());
    glm::dvec3 bmax(std::numeric_limits<double>::lowest());
    for (const auto& sm : lod.subMeshes) {
        bmin = glm::min(bmin, glm::dvec3(sm.boundsMin));
        bmax = glm::max(bmax, glm::dvec3(sm.boundsMax));
    }
    if (lod.subMeshes.empty()) {
        for (const auto& v : lod.vertices) {
            bmin = glm::min(bmin, glm::dvec3(v.position));
            bmax = glm::max(bmax, glm::dvec3(v.position));
        }
    }
    double tb = 0.0;
    if (!rayAabb(local, bmin - glm::dvec3(1e-4), bmax + glm::dvec3(1e-4), tb)) {
        return false;
    }
    double best = std::numeric_limits<double>::max();
    const auto test = [&](std::uint32_t first, std::uint32_t count, std::int32_t base) {
        for (std::uint32_t i = 0; i + 2 < count; i += 3) {
            const std::size_t i0 =
                static_cast<std::size_t>(lod.indices[first + i]) + static_cast<std::size_t>(base);
            const std::size_t i1 = static_cast<std::size_t>(lod.indices[first + i + 1]) +
                                   static_cast<std::size_t>(base);
            const std::size_t i2 = static_cast<std::size_t>(lod.indices[first + i + 2]) +
                                   static_cast<std::size_t>(base);
            if (i0 >= lod.vertices.size() || i1 >= lod.vertices.size() ||
                i2 >= lod.vertices.size()) {
                continue;
            }
            double t = 0.0;
            if (rayTriangle(local, glm::dvec3(lod.vertices[i0].position),
                            glm::dvec3(lod.vertices[i1].position),
                            glm::dvec3(lod.vertices[i2].position), t)) {
                best = std::min(best, t);
            }
        }
    };
    if (lod.subMeshes.empty()) {
        test(0, static_cast<std::uint32_t>(lod.indices.size()), 0);
    } else {
        for (const auto& sm : lod.subMeshes) {
            test(sm.firstIndex, sm.indexCount, sm.baseVertex);
        }
    }
    if (best == std::numeric_limits<double>::max()) {
        return false;
    }
    outT = best / scale; // back to world distance
    return true;
}

struct WorldXf {
    glm::dvec3 position{0.0};
    glm::dmat3 rs{1.0};
};

WorldXf worldXf(const Scene& scene, Entity e)
{
    WorldXf w;
    w.position = scene.worldPosition(e);
    w.rs = glm::dmat3(glm::mat3(scene.worldMatrix(e)));
    return w;
}

// The selectable entity for a hit: the entity itself, or the nearest ancestor
// that belongs to the document (transient model nodes select their Model).
Entity selectableOwner(const Scene& scene, Entity e, IdPath& outPath)
{
    const ECSManager& ecs = scene.ecs();
    Entity cur = e;
    std::size_t guard = 0;
    while (cur.isValid() && guard++ < 100000u) {
        const SceneEntityId* id = ecs.tryGetComponent<SceneEntityId>(cur);
        if (id != nullptr && !ecs.hasComponent<TransientComponent>(cur)) {
            outPath = id->path;
            return cur;
        }
        const Hierarchy* h = ecs.tryGetComponent<Hierarchy>(cur);
        if (h == nullptr || h->parent == kInvalidEntityIndex) {
            break;
        }
        cur = ecs.findEntity(h->parent);
    }
    return Entity{};
}

} // namespace

std::optional<PickHit> pickEntity(const Scene& scene, const Ray& ray, PickingGeometry& geometry)
{
    const ECSManager& ecs = scene.ecs();
    std::optional<PickHit> best;
    const auto consider = [&](Entity e, double t) {
        IdPath path;
        const Entity owner = selectableOwner(scene, e, path);
        if (!owner.isValid()) {
            return;
        }
        if (!best || t < best->distance) {
            best = PickHit{owner, path, t, ray.origin + ray.direction * t};
        }
    };
    for (std::size_t slot = 0; slot < ecs.capacity(); ++slot) {
        const Entity e = ecs.findEntity(static_cast<EntityIndex>(slot));
        if (!e.isValid()) {
            continue;
        }
        double t = 0.0;
        bool hasGeometry = false;
        if (const auto* mr = ecs.tryGetComponent<MeshRendererComponent>(e)) {
            if (const assets::CookedMeshLod* lod = geometry.meshLod0(mr->mesh)) {
                hasGeometry = true;
                const WorldXf w = worldXf(scene, e);
                if (rayLod(ray, *lod, w.position, w.rs, t)) {
                    consider(e, t);
                }
            }
        }
        if (const auto* node = ecs.tryGetComponent<ModelNodeComponent>(e);
            node != nullptr && node->meshIndex >= 0) {
            const assets::CookedSceneData* model = geometry.model(node->model);
            if (model != nullptr &&
                static_cast<std::size_t>(node->meshIndex) < model->embeddedMeshes.size() &&
                !model->embeddedMeshes[static_cast<std::size_t>(node->meshIndex)].lods.empty()) {
                hasGeometry = true;
                const WorldXf w = worldXf(scene, e);
                if (rayLod(ray,
                           model->embeddedMeshes[static_cast<std::size_t>(node->meshIndex)]
                               .lods.front(),
                           w.position, w.rs, t)) {
                    consider(e, t);
                }
            }
        }
        // Document entities without geometry: icon sphere.
        if (!hasGeometry && ecs.hasComponent<SceneEntityId>(e) &&
            !ecs.hasComponent<TransientComponent>(e) && !ecs.hasComponent<ModelComponent>(e)) {
            if (raySphere(ray, scene.worldPosition(e), kIconPickRadius, t)) {
                consider(e, t);
            }
        }
    }
    return best;
}

glm::dvec3 placementPoint(const Scene& scene, const Ray& ray, PickingGeometry& geometry,
                          double fallbackDistance)
{
    if (const auto hit = pickEntity(scene, ray, geometry)) {
        return hit->point;
    }
    double t = 0.0;
    if (rayPlane(ray, glm::dvec3(0.0), glm::dvec3(0.0, 1.0, 0.0), t)) {
        return ray.origin + ray.direction * t;
    }
    return ray.origin + ray.direction * fallbackDistance;
}

} // namespace ge::editor
