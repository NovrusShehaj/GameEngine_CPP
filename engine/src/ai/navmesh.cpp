// engine/src/ai/navmesh.cpp
#include "ai/navmesh.h"

#include "core/log.h"

#include "DetourNavMesh.h"
#include "DetourNavMeshBuilder.h"
#include "DetourNavMeshQuery.h"
#include "Recast.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>

namespace ge::ai
{
namespace
{

using HeightfieldPtr = std::unique_ptr<rcHeightfield, decltype(&rcFreeHeightField)>;
using CompactHeightfieldPtr =
    std::unique_ptr<rcCompactHeightfield, decltype(&rcFreeCompactHeightfield)>;
using ContourSetPtr = std::unique_ptr<rcContourSet, decltype(&rcFreeContourSet)>;
using PolyMeshPtr = std::unique_ptr<rcPolyMesh, decltype(&rcFreePolyMesh)>;
using PolyMeshDetailPtr = std::unique_ptr<rcPolyMeshDetail, decltype(&rcFreePolyMeshDetail)>;

float tileWorldSize(const NavMeshConfig& config)
{
    return static_cast<float>(config.tileSizeCells) * std::max(config.cellSize, 0.01f);
}

} // namespace

bool NavMeshBuilder::bakeTile(const assets::CookedNavSource& source, const NavMeshConfig& config,
                              const world::CellCoord& tile, NavMeshTileData& outTile,
                              std::string* outError)
{
    outTile = {};
    outTile.coord = tile;
    if (source.vertices.empty() || source.indices.size() < 3 || source.indices.size() % 3 != 0) {
        if (outError != nullptr) {
            *outError = "nav source has no usable triangles";
        }
        return false;
    }
    if (source.triangleAreas.size() != source.indices.size() / 3) {
        if (outError != nullptr) {
            *outError = "nav source area count does not match triangle count";
        }
        return false;
    }
    if (!(config.cellSize > 0.0f) || !(config.cellHeight > 0.0f) || config.tileSizeCells < 2) {
        if (outError != nullptr) {
            *outError = "invalid navmesh config";
        }
        return false;
    }

    const float cs = config.cellSize;
    const float ch = config.cellHeight;
    const rcConfig base = [&]() {
        rcConfig cfg{};
        cfg.cs = cs;
        cfg.ch = ch;
        cfg.walkableSlopeAngle = config.agentMaxSlopeDegrees;
        cfg.walkableHeight = static_cast<int>(std::ceil(config.agentHeight / ch));
        cfg.walkableClimb = static_cast<int>(std::floor(config.agentMaxClimb / ch));
        cfg.walkableRadius = static_cast<int>(std::ceil(config.agentRadius / cs));
        cfg.maxEdgeLen = static_cast<int>(12.0f / cs);
        cfg.maxSimplificationError = 1.3f;
        cfg.minRegionArea = static_cast<int>(16.0f);
        cfg.mergeRegionArea = static_cast<int>(20.0f);
        cfg.maxVertsPerPoly = 6;
        cfg.tileSize = static_cast<int>(config.tileSizeCells);
        cfg.borderSize = cfg.walkableRadius + 3;
        cfg.width = cfg.tileSize + cfg.borderSize * 2;
        cfg.height = cfg.width;
        cfg.detailSampleDist = 6.0f * cs;
        cfg.detailSampleMaxError = 1.0f * ch;
        return cfg;
    }();

    const float tw = tileWorldSize(config);
    const float tileMinX = static_cast<float>(tile.x) * tw;
    const float tileMinZ = static_cast<float>(tile.z) * tw;
    const float tileMaxX = tileMinX + tw;
    const float tileMaxZ = tileMinZ + tw;
    float minY = std::numeric_limits<float>::max();
    float maxY = std::numeric_limits<float>::lowest();
    for (const glm::vec3& v : source.vertices) {
        minY = std::min(minY, v.y);
        maxY = std::max(maxY, v.y);
    }
    if (maxY < minY) {
        if (outError != nullptr) {
            *outError = "nav source has no vertices";
        }
        return false;
    }

    rcConfig cfg = base;
    cfg.bmin[0] = tileMinX - static_cast<float>(cfg.borderSize) * cs;
    cfg.bmin[1] = minY - 1.0f;
    cfg.bmin[2] = tileMinZ - static_cast<float>(cfg.borderSize) * cs;
    cfg.bmax[0] = tileMaxX + static_cast<float>(cfg.borderSize) * cs;
    cfg.bmax[1] = maxY + config.agentHeight + 2.0f;
    cfg.bmax[2] = tileMaxZ + static_cast<float>(cfg.borderSize) * cs;

    rcContext context(false);
    HeightfieldPtr heightfield(rcAllocHeightfield(), &rcFreeHeightField);
    if (!heightfield || !rcCreateHeightfield(&context, *heightfield, cfg.width, cfg.height,
                                             cfg.bmin, cfg.bmax, cfg.cs, cfg.ch)) {
        if (outError != nullptr) {
            *outError = "rcCreateHeightfield failed";
        }
        return false;
    }

    std::vector<unsigned char> areas(source.triangleAreas.size(), RC_NULL_AREA);
    for (std::size_t i = 0; i < source.triangleAreas.size(); ++i) {
        if (source.triangleAreas[i] != 0) {
            areas[i] = RC_WALKABLE_AREA;
        }
    }

    std::vector<float> vertices;
    vertices.reserve(source.vertices.size() * 3);
    for (const glm::vec3& v : source.vertices) {
        vertices.push_back(v.x);
        vertices.push_back(v.y);
        vertices.push_back(v.z);
    }
    std::vector<int> tris;
    tris.reserve(source.indices.size());
    for (std::uint32_t index : source.indices) {
        if (index >= source.vertices.size()) {
            if (outError != nullptr) {
                *outError = "nav source index out of range";
            }
            return false;
        }
        tris.push_back(static_cast<int>(index));
    }
    rcRasterizeTriangles(&context, vertices.data(), static_cast<int>(source.vertices.size()),
                         tris.data(), areas.data(), static_cast<int>(areas.size()), *heightfield,
                         cfg.walkableClimb);

    rcFilterLowHangingWalkableObstacles(&context, cfg.walkableClimb, *heightfield);
    rcFilterLedgeSpans(&context, cfg.walkableHeight, cfg.walkableClimb, *heightfield);
    rcFilterWalkableLowHeightSpans(&context, cfg.walkableHeight, *heightfield);

    CompactHeightfieldPtr compact(rcAllocCompactHeightfield(), &rcFreeCompactHeightfield);
    if (!compact || !rcBuildCompactHeightfield(&context, cfg.walkableHeight, cfg.walkableClimb,
                                               *heightfield, *compact)) {
        if (outError != nullptr) {
            *outError = "rcBuildCompactHeightfield failed";
        }
        return false;
    }
    if (!rcErodeWalkableArea(&context, cfg.walkableRadius, *compact)) {
        if (outError != nullptr) {
            *outError = "rcErodeWalkableArea failed";
        }
        return false;
    }
    if (!rcBuildRegionsMonotone(&context, *compact, cfg.borderSize, cfg.minRegionArea,
                                cfg.mergeRegionArea)) {
        if (outError != nullptr) {
            *outError = "rcBuildRegionsMonotone failed";
        }
        return false;
    }

    ContourSetPtr contours(rcAllocContourSet(), &rcFreeContourSet);
    if (!contours ||
        !rcBuildContours(&context, *compact, cfg.maxSimplificationError, cfg.maxEdgeLen,
                         *contours) ||
        contours->nconts == 0) {
        if (outError != nullptr) {
            *outError = "rcBuildContours produced no contours";
        }
        return false;
    }

    PolyMeshPtr polyMesh(rcAllocPolyMesh(), &rcFreePolyMesh);
    if (!polyMesh || !rcBuildPolyMesh(&context, *contours, cfg.maxVertsPerPoly, *polyMesh)) {
        if (outError != nullptr) {
            *outError = "rcBuildPolyMesh failed";
        }
        return false;
    }
    PolyMeshDetailPtr detail(rcAllocPolyMeshDetail(), &rcFreePolyMeshDetail);
    if (!detail || !rcBuildPolyMeshDetail(&context, *polyMesh, *compact, cfg.detailSampleDist,
                                          cfg.detailSampleMaxError, *detail)) {
        if (outError != nullptr) {
            *outError = "rcBuildPolyMeshDetail failed";
        }
        return false;
    }

    // Recast leaves poly flags at zero; Detour's includeFlags test would then
    // reject every polygon. Mark them all walkable.
    std::vector<unsigned short> polyFlags(static_cast<std::size_t>(polyMesh->npolys), 0xFFFFu);
    dtNavMeshCreateParams params{};
    params.verts = polyMesh->verts;
    params.vertCount = polyMesh->nverts;
    params.polys = polyMesh->polys;
    params.polyAreas = polyMesh->areas;
    params.polyFlags = polyFlags.data();
    params.polyCount = polyMesh->npolys;
    params.nvp = polyMesh->nvp;
    params.detailMeshes = detail->meshes;
    params.detailVerts = detail->verts;
    params.detailVertsCount = detail->nverts;
    params.detailTris = detail->tris;
    params.detailTriCount = detail->ntris;
    params.walkableHeight = config.agentHeight;
    params.walkableRadius = config.agentRadius;
    params.walkableClimb = config.agentMaxClimb;
    params.tileX = tile.x;
    params.tileY = tile.z;
    params.tileLayer = 0;
    params.cs = cfg.cs;
    params.ch = cfg.ch;
    params.buildBvTree = true;
    rcVcopy(params.bmin, polyMesh->bmin);
    rcVcopy(params.bmax, polyMesh->bmax);

    unsigned char* navData = nullptr;
    int navDataSize = 0;
    if (!dtCreateNavMeshData(&params, &navData, &navDataSize) || navData == nullptr ||
        navDataSize <= 0) {
        if (outError != nullptr) {
            *outError = "dtCreateNavMeshData failed";
        }
        return false;
    }
    outTile.bytes.assign(navData, navData + navDataSize);
    outTile.boundsMin = glm::vec3(params.bmin[0], params.bmin[1], params.bmin[2]);
    outTile.boundsMax = glm::vec3(params.bmax[0], params.bmax[1], params.bmax[2]);
    outTile.polyCount = static_cast<std::uint32_t>(polyMesh->npolys);
    dtFree(navData);
    return true;
}

std::vector<NavMeshTileData> NavMeshBuilder::bakeRegion(const assets::CookedNavSource& source,
                                                        const NavMeshConfig& config,
                                                        const world::CellCoord& minCell,
                                                        std::uint32_t cellsX, std::uint32_t cellsZ,
                                                        std::string* outError)
{
    std::vector<NavMeshTileData> tiles;
    for (std::uint32_t z = 0; z < cellsZ; ++z) {
        for (std::uint32_t x = 0; x < cellsX; ++x) {
            NavMeshTileData tile;
            std::string error;
            if (bakeTile(source, config,
                         world::CellCoord{minCell.x + static_cast<std::int32_t>(x),
                                          minCell.z + static_cast<std::int32_t>(z)},
                         tile, &error)) {
                tiles.push_back(std::move(tile));
            } else if (outError != nullptr) {
                *outError = error;
            }
        }
    }
    return tiles;
}

NavMeshCellStreamer::NavMeshCellStreamer(NavMesh& navMesh, NavMeshConfig config,
                                         assets::CookedNavSource source)
    : m_navMesh(navMesh), m_config(config), m_source(std::move(source))
{
}

bool NavMeshCellStreamer::onCellLoaded(const world::WorldCell& cell, std::string* outError)
{
    NavMeshTileData tile;
    if (!NavMeshBuilder::bakeTile(m_source, m_config, cell.coord, tile, outError)) {
        return false;
    }
    if (!m_navMesh.addTile(tile, outError)) {
        return false;
    }
    ++m_baked;
    return true;
}

void NavMeshCellStreamer::onCellUnloading(const world::WorldCell& cell)
{
    m_navMesh.removeTile(cell.coord);
}

// ---------------------------------------------------------------------------
// Runtime navmesh
// ---------------------------------------------------------------------------
NavMesh::NavMesh(NavMeshConfig config) : m_config(config)
{
    auto* nav = dtAllocNavMesh();
    if (nav == nullptr) {
        return;
    }
    dtNavMeshParams params{};
    params.orig[0] = 0.0f;
    params.orig[1] = 0.0f;
    params.orig[2] = 0.0f;
    params.tileWidth = tileWorldSize(m_config);
    params.tileHeight = tileWorldSize(m_config);
    params.maxTiles = std::max<std::int32_t>(m_config.maxTiles, 1);
    params.maxPolys = std::max<std::int32_t>(m_config.maxPolysPerTile, 1);
    if (dtStatusFailed(nav->init(&params))) {
        dtFreeNavMesh(nav);
        return;
    }
    auto* query = dtAllocNavMeshQuery();
    if (query == nullptr || dtStatusFailed(query->init(nav, 2048))) {
        if (query != nullptr) {
            dtFreeNavMeshQuery(query);
        }
        dtFreeNavMesh(nav);
        return;
    }
    m_navMesh = nav;
    m_query = query;
}

NavMesh::~NavMesh()
{
    if (m_query != nullptr) {
        dtFreeNavMeshQuery(static_cast<dtNavMeshQuery*>(m_query));
    }
    if (m_navMesh != nullptr) {
        dtFreeNavMesh(static_cast<dtNavMesh*>(m_navMesh));
    }
}

bool NavMesh::addTile(const NavMeshTileData& tile, std::string* outError)
{
    if (m_navMesh == nullptr || !tile.valid()) {
        if (outError != nullptr) {
            *outError = "navmesh is not initialized or tile is empty";
        }
        return false;
    }
    auto* nav = static_cast<dtNavMesh*>(m_navMesh);
    removeTile(tile.coord);

    auto* data = static_cast<unsigned char*>(dtAlloc(tile.bytes.size(), DT_ALLOC_PERM));
    if (data == nullptr) {
        if (outError != nullptr) {
            *outError = "out of memory allocating nav tile";
        }
        return false;
    }
    std::memcpy(data, tile.bytes.data(), tile.bytes.size());
    dtTileRef ref = 0;
    if (dtStatusFailed(
            nav->addTile(data, static_cast<int>(tile.bytes.size()), DT_TILE_FREE_DATA, 0, &ref))) {
        dtFree(data);
        if (outError != nullptr) {
            *outError = "Detour rejected the nav tile";
        }
        return false;
    }
    m_tiles.push_back({tile.coord, ref});
    return true;
}

bool NavMesh::removeTile(const world::CellCoord& coord)
{
    if (m_navMesh == nullptr) {
        return false;
    }
    const auto it = std::find_if(m_tiles.begin(), m_tiles.end(),
                                 [&](const TileRecord& record) { return record.coord == coord; });
    if (it == m_tiles.end()) {
        return false;
    }
    auto* nav = static_cast<dtNavMesh*>(m_navMesh);
    nav->removeTile(it->ref, nullptr, nullptr);
    m_tiles.erase(it);
    return true;
}

bool NavMesh::hasTile(const world::CellCoord& coord) const
{
    return std::any_of(m_tiles.begin(), m_tiles.end(),
                       [&](const TileRecord& record) { return record.coord == coord; });
}

world::CellCoord NavMesh::cellForPoint(const glm::dvec3& point) const
{
    const double tile = static_cast<double>(tileWorldSize(m_config));
    return {static_cast<std::int32_t>(std::floor(point.x / tile)),
            static_cast<std::int32_t>(std::floor(point.z / tile))};
}

bool NavMesh::findPath(const glm::dvec3& start, const glm::dvec3& end,
                       std::vector<glm::dvec3>& outPath, std::string* outError)
{
    outPath.clear();
    if (m_navMesh == nullptr || m_query == nullptr) {
        if (outError != nullptr) {
            *outError = "navmesh is not initialized";
        }
        return false;
    }
    auto* query = static_cast<dtNavMeshQuery*>(m_query);
    dtQueryFilter filter;
    filter.setIncludeFlags(0xFFFF);
    filter.setAreaCost(0, 1.0f);

    const float startPos[3] = {static_cast<float>(start.x), static_cast<float>(start.y),
                               static_cast<float>(start.z)};
    const float endPos[3] = {static_cast<float>(end.x), static_cast<float>(end.y),
                             static_cast<float>(end.z)};
    const float extents[3] = {2.0f, 3.0f, 2.0f};
    dtPolyRef startRef = 0;
    dtPolyRef endRef = 0;
    if (dtStatusFailed(query->findNearestPoly(startPos, extents, &filter, &startRef, nullptr)) ||
        startRef == 0 ||
        dtStatusFailed(query->findNearestPoly(endPos, extents, &filter, &endRef, nullptr)) ||
        endRef == 0) {
        if (outError != nullptr) {
            *outError = "start or end is outside the loaded navmesh";
        }
        return false;
    }

    dtPolyRef path[256];
    int pathCount = 0;
    if (dtStatusFailed(
            query->findPath(startRef, endRef, startPos, endPos, &filter, path, &pathCount, 256)) ||
        pathCount == 0) {
        if (outError != nullptr) {
            *outError = "no path between the requested points";
        }
        return false;
    }

    float straight[256 * 3];
    unsigned char straightFlags[256];
    dtPolyRef straightPolys[256];
    int straightCount = 0;
    if (dtStatusFailed(query->findStraightPath(startPos, endPos, path, pathCount, straight,
                                               straightFlags, straightPolys, &straightCount,
                                               256))) {
        if (outError != nullptr) {
            *outError = "findStraightPath failed";
        }
        return false;
    }
    outPath.reserve(static_cast<std::size_t>(straightCount));
    for (int i = 0; i < straightCount; ++i) {
        const std::size_t at = static_cast<std::size_t>(i) * 3;
        outPath.emplace_back(straight[at], straight[at + 1], straight[at + 2]);
    }
    return !outPath.empty();
}

bool NavMesh::closestPoint(const glm::dvec3& point, glm::dvec3& outPoint) const
{
    if (m_navMesh == nullptr || m_query == nullptr) {
        return false;
    }
    auto* query = static_cast<dtNavMeshQuery*>(m_query);
    dtQueryFilter filter;
    filter.setIncludeFlags(0xFFFF);
    const float pos[3] = {static_cast<float>(point.x), static_cast<float>(point.y),
                          static_cast<float>(point.z)};
    const float extents[3] = {4.0f, 4.0f, 4.0f};
    dtPolyRef ref = 0;
    float closest[3] = {0.0f, 0.0f, 0.0f};
    if (dtStatusFailed(query->findNearestPoly(pos, extents, &filter, &ref, nullptr)) || ref == 0 ||
        dtStatusFailed(query->closestPointOnPoly(ref, pos, closest, nullptr))) {
        return false;
    }
    outPoint = glm::dvec3(closest[0], closest[1], closest[2]);
    return true;
}

std::uint64_t NavMesh::stateHash() const
{
    std::uint64_t h = 1469598103934665603ull;
    for (const TileRecord& tile : m_tiles) {
        const auto bytes = reinterpret_cast<const std::uint8_t*>(&tile.coord);
        for (std::size_t i = 0; i < sizeof(tile.coord); ++i) {
            h ^= bytes[i];
            h *= 1099511628211ull;
        }
        h ^= tile.ref;
        h *= 1099511628211ull;
    }
    return h;
}

} // namespace ge::ai
