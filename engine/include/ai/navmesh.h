// engine/include/ai/navmesh.h
// M7-08 navigation: Recast bake + Detour tiled navmesh, streamed by cell.
//
// Recast turns a cooked triangle soup (M4-06 `CookedNavSource`) into Detour
// tile data. The runtime never bakes; it adds/removes the tile for a world cell
// as the partition streams. Behaviour trees live beside this API and drive the
// agents whose steering consumes `findPath`.
#pragma once

#include "assets/cooked_formats.h"
#include "world/world_partition.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ge::ai
{

struct NavMeshConfig {
    float agentRadius = 0.4f;
    float agentHeight = 1.8f;
    float agentMaxClimb = 0.4f;
    float agentMaxSlopeDegrees = 45.0f;
    float cellSize = 0.3f;
    float cellHeight = 0.2f;
    // Tile edge in cells. Tile world size = tileSizeCells * cellSize.
    std::uint32_t tileSizeCells = 32;
    std::int32_t maxTiles = 256;
    std::int32_t maxPolysPerTile = 4096;
};

struct NavMeshTileData {
    world::CellCoord coord{};
    std::vector<std::uint8_t> bytes;
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};
    std::uint32_t polyCount = 0;

    bool valid() const noexcept
    {
        return !bytes.empty();
    }
};

class NavMeshBuilder
{
public:
    // Bakes one tile from `source`. Triangles are rasterized against the tile
    // bounds; geometry outside is clipped by the rasterizer. Recast is
    // deterministic for a fixed source and config.
    static bool bakeTile(const assets::CookedNavSource& source, const NavMeshConfig& config,
                         const world::CellCoord& tile, NavMeshTileData& outTile,
                         std::string* outError = nullptr);

    // Bakes the same source into every cell of a square region (offline tool
    // convenience). Empty cells produce no tile.
    static std::vector<NavMeshTileData> bakeRegion(const assets::CookedNavSource& source,
                                                   const NavMeshConfig& config,
                                                   const world::CellCoord& minCell,
                                                   std::uint32_t cellsX, std::uint32_t cellsZ,
                                                   std::string* outError = nullptr);
};

class NavMesh
{
public:
    explicit NavMesh(NavMeshConfig config = {});
    ~NavMesh();

    NavMesh(const NavMesh&) = delete;
    NavMesh& operator=(const NavMesh&) = delete;
    NavMesh(NavMesh&&) = delete;
    NavMesh& operator=(NavMesh&&) = delete;

    const NavMeshConfig& config() const noexcept
    {
        return m_config;
    }
    bool isInitialized() const noexcept
    {
        return m_navMesh != nullptr;
    }

    // Adds a tile. Re-adding the same cell replaces it. Returns false when
    // Detour rejects the data.
    bool addTile(const NavMeshTileData& tile, std::string* outError = nullptr);
    bool removeTile(const world::CellCoord& coord);
    bool hasTile(const world::CellCoord& coord) const;
    std::size_t tileCount() const noexcept
    {
        return m_tiles.size();
    }

    // Path queries. `outPath` includes the start and end. Returns false when
    // either endpoint is off the mesh or no path exists.
    bool findPath(const glm::dvec3& start, const glm::dvec3& end, std::vector<glm::dvec3>& outPath,
                  std::string* outError = nullptr);
    bool closestPoint(const glm::dvec3& point, glm::dvec3& outPoint) const;

    // Streaming helper: the cell the point falls in.
    world::CellCoord cellForPoint(const glm::dvec3& point) const;

    std::uint64_t stateHash() const;

private:
    struct TileRecord {
        world::CellCoord coord{};
        std::uint32_t ref = 0;
    };

    NavMeshConfig m_config;
    void* m_navMesh = nullptr; // dtNavMesh*
    void* m_query = nullptr;   // dtNavMeshQuery*
    std::vector<TileRecord> m_tiles;
};

// Binds navmesh tiles to world-cell load/unload events. The cell load callback
// bakes (the cooker normally pre-bakes; this in-process path is for procedural
// worlds) and adds the Detour tile; unload removes it. The nav graph therefore
// follows the same streaming radius as geometry.
class NavMeshCellStreamer
{
public:
    NavMeshCellStreamer(NavMesh& navMesh, NavMeshConfig config, assets::CookedNavSource source);
    bool onCellLoaded(const world::WorldCell& cell, std::string* outError = nullptr);
    void onCellUnloading(const world::WorldCell& cell);

    std::size_t bakedTileCount() const noexcept
    {
        return m_baked;
    }

private:
    NavMesh& m_navMesh;
    NavMeshConfig m_config;
    assets::CookedNavSource m_source;
    std::size_t m_baked = 0;
};

} // namespace ge::ai
