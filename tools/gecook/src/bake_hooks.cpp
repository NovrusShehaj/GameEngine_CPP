// tools/gecook/src/bake_hooks.cpp (M4-06)
#include "gecook/bake_hooks.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <tuple>

namespace ge::cook
{

namespace
{

void setError(std::string* outError, std::string message)
{
    if (outError != nullptr) {
        *outError = std::move(message);
    }
}

bool finite(const glm::vec3& v) noexcept
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

} // namespace

void weldTriangles(std::span<const glm::vec3> positions, std::span<const std::uint32_t> indices,
                   float epsilon, std::vector<glm::vec3>& outPositions,
                   std::vector<std::uint32_t>& outIndices,
                   std::vector<std::uint32_t>* outKeptTriangles)
{
    outPositions.clear();
    outIndices.clear();
    if (outKeptTriangles != nullptr) {
        outKeptTriangles->clear();
    }
    const double inv = 1.0 / static_cast<double>(std::max(epsilon, 1e-9f));
    using Key = std::tuple<std::int64_t, std::int64_t, std::int64_t>;
    std::map<Key, std::uint32_t> lookup;
    std::vector<std::uint32_t> remap(positions.size(), std::numeric_limits<std::uint32_t>::max());
    const auto weld = [&](std::uint32_t i) -> std::uint32_t {
        if (remap[i] != std::numeric_limits<std::uint32_t>::max()) {
            return remap[i];
        }
        const glm::vec3& p = positions[i];
        const Key k{static_cast<std::int64_t>(std::llround(static_cast<double>(p.x) * inv)),
                    static_cast<std::int64_t>(std::llround(static_cast<double>(p.y) * inv)),
                    static_cast<std::int64_t>(std::llround(static_cast<double>(p.z) * inv))};
        const auto [it, inserted] =
            lookup.emplace(k, static_cast<std::uint32_t>(outPositions.size()));
        if (inserted) {
            outPositions.push_back(p);
        }
        remap[i] = it->second;
        return it->second;
    };
    for (std::size_t t = 0; t + 2 < indices.size(); t += 3) {
        const std::uint32_t a = indices[t];
        const std::uint32_t b = indices[t + 1];
        const std::uint32_t c = indices[t + 2];
        if (a >= positions.size() || b >= positions.size() || c >= positions.size() ||
            !finite(positions[a]) || !finite(positions[b]) || !finite(positions[c])) {
            continue;
        }
        const std::uint32_t wa = weld(a);
        const std::uint32_t wb = weld(b);
        const std::uint32_t wc = weld(c);
        if (wa == wb || wb == wc || wa == wc) {
            continue; // collapsed by welding
        }
        const glm::vec3 n =
            glm::cross(outPositions[wb] - outPositions[wa], outPositions[wc] - outPositions[wa]);
        if (glm::dot(n, n) <= 1e-20f) {
            continue; // zero area
        }
        outIndices.push_back(wa);
        outIndices.push_back(wb);
        outIndices.push_back(wc);
        if (outKeptTriangles != nullptr) {
            outKeptTriangles->push_back(static_cast<std::uint32_t>(t / 3u));
        }
    }
}

bool DefaultCollisionBakeHook::bake(const CollisionBakeInput& input,
                                    assets::CookedCollisionShape& output, std::string* outError)
{
    output = assets::CookedCollisionShape{};
    output.kind = static_cast<std::uint8_t>(input.shape);
    output.layer = input.layer;
    output.isStatic = input.isStatic;
    output.isTrigger = input.isTrigger;
    output.center = input.center;
    output.halfExtents = input.halfExtents;
    output.radius = input.radius;
    output.halfHeight = input.halfHeight;

    glm::vec3 bmin(std::numeric_limits<float>::max());
    glm::vec3 bmax(std::numeric_limits<float>::lowest());
    bool haveGeometry = false;
    for (const glm::vec3& p : input.positions) {
        if (finite(p)) {
            bmin = glm::min(bmin, p);
            bmax = glm::max(bmax, p);
            haveGeometry = true;
        }
    }

    switch (input.shape) {
    case ColliderShape::Box:
        if (haveGeometry) {
            output.center = (bmin + bmax) * 0.5f;
            output.halfExtents = glm::max((bmax - bmin) * 0.5f, glm::vec3(1e-3f));
        }
        return true;
    case ColliderShape::Sphere:
        if (haveGeometry) {
            output.center = (bmin + bmax) * 0.5f;
            float r2 = 0.0f;
            for (const glm::vec3& p : input.positions) {
                if (finite(p)) {
                    const glm::vec3 d = p - output.center;
                    r2 = std::max(r2, glm::dot(d, d));
                }
            }
            output.radius = std::max(std::sqrt(r2), 1e-3f);
        }
        return true;
    case ColliderShape::Capsule:
        if (haveGeometry) {
            // Upright (Y) capsule enclosing the bounds' horizontal footprint.
            const glm::vec3 half = (bmax - bmin) * 0.5f;
            output.center = (bmin + bmax) * 0.5f;
            output.radius = std::max(std::max(half.x, half.z), 1e-3f);
            output.halfHeight = std::max(half.y - output.radius, 0.0f);
        }
        return true;
    case ColliderShape::ConvexHull: {
        if (!haveGeometry) {
            setError(outError, input.sourceName + ": a convex hull collider needs geometry");
            return false;
        }
        // Weld the point cloud directly (the triangle welder drops lone points).
        std::map<std::tuple<std::int64_t, std::int64_t, std::int64_t>, std::size_t> seen;
        for (const glm::vec3& p : input.positions) {
            if (!finite(p)) {
                continue;
            }
            const auto key = std::make_tuple(std::llround(static_cast<double>(p.x) * 1e5),
                                             std::llround(static_cast<double>(p.y) * 1e5),
                                             std::llround(static_cast<double>(p.z) * 1e5));
            if (seen.emplace(key, output.points.size()).second) {
                output.points.push_back(p);
            }
        }
        if (output.points.size() < 4u) {
            setError(outError,
                     input.sourceName + ": a convex hull needs at least 4 distinct points");
            return false;
        }
        output.center = (bmin + bmax) * 0.5f;
        output.halfExtents = (bmax - bmin) * 0.5f;
        return true;
    }
    case ColliderShape::TriangleMesh: {
        weldTriangles(input.positions, input.indices, 1e-5f, output.points, output.indices);
        if (output.indices.empty()) {
            setError(outError,
                     input.sourceName + ": a mesh collider needs non-degenerate triangles");
            return false;
        }
        output.center = (bmin + bmax) * 0.5f;
        output.halfExtents = (bmax - bmin) * 0.5f;
        return true;
    }
    }
    setError(outError, input.sourceName + ": unknown collider shape");
    return false;
}

bool DefaultNavMeshBakeHook::bake(const NavBakeInput& input, assets::CookedNavSource& output,
                                  std::string* outError)
{
    output = assets::CookedNavSource{};
    output.agentRadius = input.agentRadius;
    output.agentHeight = input.agentHeight;
    output.agentMaxClimb = input.agentMaxClimb;
    output.agentMaxSlopeDegrees = input.agentMaxSlopeDegrees;
    output.cellSize = input.cellSize;
    output.cellHeight = input.cellHeight;
    if (input.triangleAreas.size() * 3u != input.indices.size()) {
        setError(outError, input.sourceName + ": one area id per triangle is required");
        return false;
    }
    std::vector<std::uint32_t> kept;
    weldTriangles(input.vertices, input.indices, 1e-5f, output.vertices, output.indices, &kept);
    const float cosMaxSlope = std::cos(glm::radians(input.agentMaxSlopeDegrees));
    output.triangleAreas.reserve(kept.size());
    for (std::size_t t = 0; t < kept.size(); ++t) {
        std::uint8_t area = input.triangleAreas[kept[t]];
        const glm::vec3& a = output.vertices[output.indices[t * 3]];
        const glm::vec3& b = output.vertices[output.indices[t * 3 + 1]];
        const glm::vec3& c = output.vertices[output.indices[t * 3 + 2]];
        const glm::vec3 n = glm::normalize(glm::cross(b - a, c - a));
        if (area != 0u && n.y < cosMaxSlope) {
            area = 0u; // too steep to walk on
        }
        output.triangleAreas.push_back(area);
    }
    return true;
}

BakeHookRegistry& BakeHookRegistry::instance()
{
    static BakeHookRegistry s_registry;
    return s_registry;
}

BakeHookRegistry::BakeHookRegistry()
{
    resetToDefaults();
}

void BakeHookRegistry::setCollisionHook(std::shared_ptr<ICollisionBakeHook> hook)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_collision = hook ? std::move(hook) : std::make_shared<DefaultCollisionBakeHook>();
}

void BakeHookRegistry::setNavMeshHook(std::shared_ptr<INavMeshBakeHook> hook)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_nav = hook ? std::move(hook) : std::make_shared<DefaultNavMeshBakeHook>();
}

void BakeHookRegistry::resetToDefaults()
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_collision = std::make_shared<DefaultCollisionBakeHook>();
    m_nav = std::make_shared<DefaultNavMeshBakeHook>();
}

std::shared_ptr<ICollisionBakeHook> BakeHookRegistry::collisionHook() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_collision;
}

std::shared_ptr<INavMeshBakeHook> BakeHookRegistry::navMeshHook() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_nav;
}

std::string BakeHookRegistry::signature() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return "collision=" + std::string(m_collision->name()) + "@" +
           std::to_string(m_collision->version()) + ";nav=" + std::string(m_nav->name()) + "@" +
           std::to_string(m_nav->version());
}

} // namespace ge::cook
