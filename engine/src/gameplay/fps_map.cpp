// engine/src/gameplay/fps_map.cpp
// Capstone A map loading, static physics and bot navigation (M6-08).
#include "gameplay/fps_map.h"

#include "assets/cooked_formats.h"
#include "assets/pak_archive.h"
#include "core/Transform.h"
#include "ecs/ECSManager.h"
#include "physics/physics_world.h"
#include "scene/components.h"
#include "scene/cooked_scene.h"
#include "scene/reflection.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <map>
#include <queue>

namespace ge::gameplay
{
namespace
{

void setError(std::string* out, std::string text)
{
    if (out != nullptr) {
        *out = std::move(text);
    }
}

float yawOf(const glm::quat& q)
{
    // The yaw that rotates -Z onto the quaternion's forward, ignoring pitch.
    const glm::vec3 f = q * glm::vec3(0.0f, 0.0f, -1.0f);
    return std::atan2(-f.x, -f.z);
}

bool finite(const glm::vec3& v)
{
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

struct Hasher {
    std::uint64_t h = 1469598103934665603ULL;
    void byte(std::uint8_t b)
    {
        h ^= b;
        h *= 1099511628211ULL;
    }
    void u32(std::uint32_t v)
    {
        for (unsigned i = 0; i < 4; ++i) {
            byte(static_cast<std::uint8_t>(v >> (i * 8)));
        }
    }
    void f(float v)
    {
        u32(std::bit_cast<std::uint32_t>(v));
    }
    void v3(const glm::vec3& v)
    {
        f(v.x);
        f(v.y);
        f(v.z);
    }
    void str(std::string_view s)
    {
        u32(static_cast<std::uint32_t>(s.size()));
        for (char c : s) {
            byte(static_cast<std::uint8_t>(c));
        }
    }
};

} // namespace

bool MapData::inSite(const glm::vec3& feet) const noexcept
{
    if (!hasSite) {
        return false;
    }
    const glm::vec3 d = glm::abs(feet - siteCenter);
    return d.x <= siteHalfExtents.x && d.z <= siteHalfExtents.z &&
           feet.y >= siteCenter.y - siteHalfExtents.y - 0.5f &&
           feet.y <= siteCenter.y + siteHalfExtents.y;
}

bool MapData::inBounds(const glm::vec3& feet) const noexcept
{
    return finite(feet) && feet.x >= boundsMin.x && feet.x <= boundsMax.x &&
           feet.z >= boundsMin.z && feet.z <= boundsMax.z && feet.y >= boundsMin.y - 2.0f &&
           feet.y <= boundsMax.y + 8.0f;
}

std::uint64_t computeMapHash(const MapData& map)
{
    Hasher h;
    h.str(map.name);
    h.u32(static_cast<std::uint32_t>(map.solids.size()));
    for (const MapSolid& s : map.solids) {
        h.v3(s.center);
        h.v3(s.halfExtents);
        h.f(s.rotation.x);
        h.f(s.rotation.y);
        h.f(s.rotation.z);
        h.f(s.rotation.w);
    }
    for (std::size_t team = 0; team < map.spawns.size(); ++team) {
        h.u32(static_cast<std::uint32_t>(map.spawns[team].size()));
        for (const MapSpawn& s : map.spawns[team]) {
            h.v3(s.feet);
            h.f(s.yaw);
        }
    }
    h.byte(map.hasSite ? 1 : 0);
    h.v3(map.siteCenter);
    h.v3(map.siteHalfExtents);
    h.u32(static_cast<std::uint32_t>(map.waypoints.size()));
    for (const MapWaypoint& w : map.waypoints) {
        h.v3(w.feet);
        h.u32(static_cast<std::uint32_t>(w.links.size()));
        for (std::uint16_t l : w.links) {
            h.u32(l);
        }
    }
    return h.h;
}

bool mapFromScene(const Scene& scene, MapData& out, std::string* outError)
{
    MapData map;
    const ECSManager& ecs = scene.ecs();

    // Document order, independent of ECS slot reuse.
    std::map<IdPath, Entity> ordered;
    for (EntityIndex i = 0; i < ecs.capacity(); ++i) {
        const Entity e = ecs.findEntity(i);
        if (!e.isValid()) {
            continue;
        }
        const auto* id = ecs.tryGetComponent<SceneEntityId>(e);
        IdPath key = id != nullptr ? id->path : IdPath{0xFFFFFFFFull, i};
        ordered.emplace(std::move(key), e);
    }

    bool siteSeen = false;
    for (const auto& [path, e] : ordered) {
        (void)path;
        const Transform* t = scene.transform(e);
        if (t == nullptr) {
            continue;
        }
        const glm::vec3 position(t->worldPosition());
        const glm::quat rotation = t->rotation();
        const auto* name = ecs.tryGetComponent<Name>(e);
        const std::string label = name != nullptr ? name->value : std::string("entity");

        if (const auto* c = ecs.tryGetComponent<ColliderComponent>(e)) {
            if (!c->isTrigger) {
                if (c->shape != ColliderShape::Box || !c->isStatic) {
                    setError(outError, "map solid '" + label +
                                           "' must be a static box collider (blockout geometry)");
                    return false;
                }
                MapSolid s;
                s.name = label;
                s.center = position + rotation * c->center;
                s.halfExtents = c->halfExtents;
                s.rotation = rotation;
                if (!finite(s.center) || !finite(s.halfExtents) ||
                    glm::any(glm::lessThanEqual(s.halfExtents, glm::vec3(0.0f)))) {
                    setError(outError, "map solid '" + label + "' has invalid extents");
                    return false;
                }
                map.solids.push_back(std::move(s));
            }
        }
        if (const auto* sp = ecs.tryGetComponent<SpawnPointComponent>(e)) {
            if (sp->tag == "spawn") {
                if (sp->team != 1 && sp->team != 2) {
                    setError(outError, "spawn '" + label + "' must be team 1 or 2");
                    return false;
                }
                map.spawns[static_cast<std::size_t>(sp->team)].push_back(
                    {position, yawOf(rotation)});
            } else if (sp->tag == "waypoint") {
                map.waypoints.push_back({position, {}});
            }
        }
        if (const auto* tv = ecs.tryGetComponent<TriggerVolumeComponent>(e)) {
            if (tv->tag == "bombsite") {
                if (siteSeen) {
                    setError(outError, "a map has exactly one bombsite");
                    return false;
                }
                siteSeen = true;
                map.hasSite = true;
                map.siteCenter = position;
                map.siteHalfExtents = tv->halfExtents;
            }
        }
    }

    if (map.solids.empty()) {
        setError(outError, "map has no solid geometry");
        return false;
    }
    for (int team = 1; team <= 2; ++team) {
        if (map.spawns[static_cast<std::size_t>(team)].size() < 5) {
            setError(outError, "map needs five spawns for team " + std::to_string(team));
            return false;
        }
    }
    if (!map.hasSite) {
        setError(outError, "map has no bombsite trigger");
        return false;
    }
    if (map.waypoints.size() > 4096) {
        setError(outError, "too many waypoints");
        return false;
    }

    map.boundsMin = glm::vec3(std::numeric_limits<float>::max());
    map.boundsMax = glm::vec3(std::numeric_limits<float>::lowest());
    for (const MapSolid& s : map.solids) {
        // Conservative world AABB of the oriented box.
        const glm::mat3 r = glm::mat3_cast(s.rotation);
        const glm::vec3 extent = glm::abs(r[0]) * s.halfExtents.x +
                                 glm::abs(r[1]) * s.halfExtents.y +
                                 glm::abs(r[2]) * s.halfExtents.z;
        map.boundsMin = glm::min(map.boundsMin, s.center - extent);
        map.boundsMax = glm::max(map.boundsMax, s.center + extent);
    }
    map.contentHash = computeMapHash(map);
    out = std::move(map);
    return true;
}

bool mapFromCookedLevel(std::span<const std::uint8_t> bytes, MapData& out, std::string* outError)
{
    assets::CookedLevelData level;
    std::string err;
    if (!assets::CookedLevelData::deserialize(bytes, level, &err)) {
        setError(outError, "cooked level: " + err);
        return false;
    }
    ECSManager ecs;
    Scene scene(ecs);
    const scene::CookedInstantiateResult r =
        scene::instantiateCookedEntities(level.entities, scene, scene::defaultComponentRegistry());
    if (!r.ok) {
        setError(outError, "level instantiate: " + r.error);
        return false;
    }
    scene.updateTransforms();
    if (!mapFromScene(scene, out, outError)) {
        return false;
    }
    out.name = level.name;
    out.contentHash = computeMapHash(out);
    return true;
}

bool loadMapFromPak(const assets::PakArchive& pak, std::string_view logicalPath, MapData& out,
                    std::string* outError)
{
    std::vector<std::uint8_t> bytes;
    std::string err;
    if (!pak.readEntryBytesByPath(logicalPath, bytes, &err)) {
        setError(outError, std::string(logicalPath) + ": " + err);
        return false;
    }
    return mapFromCookedLevel(bytes, out, outError);
}

std::size_t buildMapPhysics(const MapData& map, physics::PhysicsWorld& world)
{
    std::size_t created = 0;
    for (const MapSolid& s : map.solids) {
        physics::BodyDesc desc;
        desc.shape = physics::ShapeDesc::box(s.halfExtents);
        desc.motion = physics::MotionType::Static;
        desc.layer = physics::ObjectLayer::Static;
        desc.collisionMask = physics::defaultCollisionMask(physics::ObjectLayer::Static);
        desc.position = glm::dvec3(s.center);
        desc.rotation = s.rotation;
        desc.friction = 0.8f;
        if (world.createBody(desc) != 0) {
            ++created;
        }
    }
    return created;
}

bool lineOfSight(const physics::PhysicsWorld& world, const glm::vec3& from, const glm::vec3& to)
{
    const glm::vec3 delta = to - from;
    const float distance = glm::length(delta);
    if (!std::isfinite(distance)) {
        return false;
    }
    if (distance < 1.0e-4f) {
        return true;
    }
    physics::QueryFilter filter;
    filter.layers = physics::layerBit(physics::ObjectLayer::Static);
    filter.ignoreSensors = true;
    const physics::RayHit hit = world.rayCast(glm::dvec3(from), delta / distance, distance, filter);
    return !hit.hit || hit.fraction * distance >= distance - 1.0e-3f;
}

void linkWaypoints(MapData& map, const physics::PhysicsWorld& world)
{
    constexpr float kMaxLink = 16.0f;
    constexpr float kMaxRise = 1.0f;
    for (MapWaypoint& w : map.waypoints) {
        w.links.clear();
    }
    for (std::size_t i = 0; i < map.waypoints.size(); ++i) {
        for (std::size_t j = i + 1; j < map.waypoints.size(); ++j) {
            const glm::vec3 a = map.waypoints[i].feet;
            const glm::vec3 b = map.waypoints[j].feet;
            const glm::vec2 flat(b.x - a.x, b.z - a.z);
            const float horizontal = glm::length(flat);
            if (horizontal > kMaxLink || horizontal < 0.25f || std::abs(b.y - a.y) > kMaxRise) {
                continue;
            }
            // The path must clear a character-wide corridor at knee and chest
            // height: a 0.35 m capsule cannot squeeze through a ray-wide gap.
            const glm::vec2 dir = flat / horizontal;
            const glm::vec3 side(-dir.y * 0.36f, 0.0f, dir.x * 0.36f);
            bool clear = true;
            for (float height : {0.5f, 1.4f}) {
                for (float s : {-1.0f, 0.0f, 1.0f}) {
                    const glm::vec3 o(0.0f, height, 0.0f);
                    if (!lineOfSight(world, a + o + side * s, b + o + side * s)) {
                        clear = false;
                        break;
                    }
                }
                if (!clear) {
                    break;
                }
            }
            if (clear) {
                map.waypoints[i].links.push_back(static_cast<std::uint16_t>(j));
                map.waypoints[j].links.push_back(static_cast<std::uint16_t>(i));
            }
        }
    }
    map.contentHash = computeMapHash(map);
}

std::vector<std::uint16_t> findPath(const MapData& map, std::uint16_t from, std::uint16_t to)
{
    const std::size_t n = map.waypoints.size();
    if (from >= n || to >= n) {
        return {};
    }
    std::vector<float> g(n, std::numeric_limits<float>::infinity());
    std::vector<int> parent(n, -1);
    using Item = std::pair<float, std::uint16_t>;
    std::priority_queue<Item, std::vector<Item>, std::greater<>> open;
    g[from] = 0.0f;
    open.emplace(glm::distance(map.waypoints[from].feet, map.waypoints[to].feet), from);
    while (!open.empty()) {
        const auto [f, node] = open.top();
        open.pop();
        (void)f;
        if (node == to) {
            break;
        }
        for (std::uint16_t next : map.waypoints[node].links) {
            const float cost =
                g[node] + glm::distance(map.waypoints[node].feet, map.waypoints[next].feet);
            if (cost < g[next]) {
                g[next] = cost;
                parent[next] = node;
                open.emplace(cost + glm::distance(map.waypoints[next].feet, map.waypoints[to].feet),
                             next);
            }
        }
    }
    if (!std::isfinite(g[to])) {
        return {};
    }
    std::vector<std::uint16_t> path;
    for (int at = to; at != -1; at = parent[static_cast<std::size_t>(at)]) {
        path.push_back(static_cast<std::uint16_t>(at));
    }
    std::reverse(path.begin(), path.end());
    return path;
}

int nearestWaypoint(const MapData& map, const glm::vec3& feet, const physics::PhysicsWorld* world)
{
    if (map.waypoints.empty()) {
        return -1;
    }
    // Nearest first: the first waypoint with a clear line is the answer, so a
    // typical query casts one or two rays instead of one per waypoint.
    std::vector<std::pair<float, int>> order;
    order.reserve(map.waypoints.size());
    for (std::size_t i = 0; i < map.waypoints.size(); ++i) {
        order.emplace_back(glm::distance(map.waypoints[i].feet, feet), static_cast<int>(i));
    }
    std::sort(order.begin(), order.end());
    if (world != nullptr) {
        for (const auto& [distance, index] : order) {
            (void)distance;
            if (lineOfSight(*world, feet + glm::vec3(0.0f, 0.6f, 0.0f),
                            map.waypoints[static_cast<std::size_t>(index)].feet +
                                glm::vec3(0.0f, 0.6f, 0.0f))) {
                return index;
            }
        }
    }
    return order.front().second;
}

void prepareMap(MapData& map)
{
    physics::PhysicsWorldConfig c;
    c.workerThreads = 1;
    c.maxBodies = 4096;
    c.maxBodyPairs = 4096;
    c.maxContactConstraints = 1024;
    c.tempAllocatorBytes = 1u << 20u;
    physics::PhysicsWorld world(c);
    buildMapPhysics(map, world);
    linkWaypoints(map, world);
}

} // namespace ge::gameplay
