// engine/include/gameplay/fps_map.h
// Capstone A map data: what the dedicated server and every client derive from
// the same cooked level (M6-08).
//
// A map is an ordinary M4 level document authored in geeditor and cooked by
// gecook (D-12): static box colliders are the solid world, SpawnPoint
// components tagged "spawn" (team 1 or 2) are the team spawns, a
// TriggerVolume tagged "bombsite" is the objective, and SpawnPoint components
// tagged "waypoint" (team 0) are bot navigation nodes. The server and the
// clients build their Jolt world from this data in the same order, so client
// prediction collides with exactly the geometry the server does.
#pragma once

#include "core/Scene.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ge::assets
{
class PakArchive;
}
namespace ge::physics
{
class PhysicsWorld;
}

namespace ge::gameplay
{

struct MapSolid {
    std::string name;
    glm::vec3 center{0.0f};
    glm::vec3 halfExtents{0.5f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
};

struct MapSpawn {
    glm::vec3 feet{0.0f};
    float yaw = 0.0f; // radians, 0 faces -Z
};

struct MapWaypoint {
    glm::vec3 feet{0.0f};
    std::vector<std::uint16_t> links; // derived by linkWaypoints
};

struct MapData {
    std::string name;
    std::vector<MapSolid> solids;
    std::array<std::vector<MapSpawn>, 3> spawns; // indexed by team (1, 2)
    bool hasSite = false;
    glm::vec3 siteCenter{0.0f};
    glm::vec3 siteHalfExtents{0.0f};
    std::vector<MapWaypoint> waypoints;
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};
    // FNV-1a over every gameplay-relevant field (bitwise floats). The server
    // sends it in the welcome; a client with different map data refuses to
    // play, because its prediction would collide with different geometry.
    std::uint64_t contentHash = 0;

    bool inSite(const glm::vec3& feet) const noexcept;
    // True when `feet` is inside the playable bounds (a little above the
    // floor and below the highest solid).
    bool inBounds(const glm::vec3& feet) const noexcept;
};

// Reads a map from a populated scene (call updateTransforms first). Order is
// by document path, never by ECS index, so two loads produce identical data.
bool mapFromScene(const Scene& scene, MapData& out, std::string* outError = nullptr);

// Instantiates a cooked .gelevel into a private scene and reads it.
bool mapFromCookedLevel(std::span<const std::uint8_t> levelBytes, MapData& out,
                        std::string* outError = nullptr);

// Reads `logicalPath` (e.g. "maps/switchyard.level") from a pak.
bool loadMapFromPak(const assets::PakArchive& pak, std::string_view logicalPath, MapData& out,
                    std::string* outError = nullptr);

// Creates one static body per solid, in data order. Returns the body count.
std::size_t buildMapPhysics(const MapData& map, physics::PhysicsWorld& world);

// Links waypoints that a standing character can walk between: horizontal
// distance, height step, and clear line of sight at knee and chest height on
// both sides of the path. Recomputes contentHash.
void linkWaypoints(MapData& map, const physics::PhysicsWorld& world);

// A* over the waypoint graph. Returns the node sequence from `from` to `to`
// inclusive, or empty when unreachable.
std::vector<std::uint16_t> findPath(const MapData& map, std::uint16_t from, std::uint16_t to);

// The nearest waypoint with clear line of sight from `feet`, or the nearest
// overall when none is visible. -1 when the map has no waypoints.
int nearestWaypoint(const MapData& map, const glm::vec3& feet,
                    const physics::PhysicsWorld* world = nullptr);

// Straight-line visibility against the static world.
bool lineOfSight(const physics::PhysicsWorld& world, const glm::vec3& from, const glm::vec3& to);

std::uint64_t computeMapHash(const MapData& map);

// Everything a server or client does after loading: link the waypoints in a
// private static world and finalize the content hash. Both endpoints call
// this, so their hashes agree.
void prepareMap(MapData& map);

} // namespace ge::gameplay
