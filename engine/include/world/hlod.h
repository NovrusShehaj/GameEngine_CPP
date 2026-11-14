// engine/include/world/hlod.h
// M7-04 HLOD: offline-generated merged proxies per cell cluster, plus
// pre-rendered directional impostors.
//
// The builder runs in `gecook`/the editor, never at runtime: it merges the
// static geometry of a group of streamed cells, simplifies it into a small LOD
// chain by deterministic vertex clustering, and renders eight yaw-direction
// impostor images for the far distance. The runtime selects one representation
// per cluster by distance and never sees the source meshes.
//
// All input and output positions are cluster-local floats; `HlodCluster::origin`
// is the double-precision world cell coordinate. This is the same
// camera-relative/local-space split used by the renderer (D-13).
#pragma once

#include "world/world_partition.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace ge::world
{

struct HlodVertex {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec2 uv{0.0f};
    glm::vec4 color{1.0f};

    bool operator==(const HlodVertex&) const = default;
};

struct HlodSourceMesh {
    std::string name;
    std::vector<glm::vec3> positions;
    std::vector<glm::vec3> normals;
    std::vector<glm::vec2> uvs;
    std::vector<glm::vec4> colors;
    std::vector<std::uint32_t> indices;
};

struct HlodConfig {
    // LOD0 is the merged full-detail geometry. Each subsequent level coarsens
    // vertices into a grid with this base cell size, doubling per level.
    std::uint32_t levelCount = 4;
    float mergeCellSize = 0.5f;
    // Stop adding levels once a level is at or below this triangle count.
    std::uint32_t targetTriangles = 256;
    // Impostor atlas resolution per direction.
    std::uint32_t impostorResolution = 64;
    std::uint32_t impostorDirections = 8;
    // Cluster distance thresholds for full geometry / proxy / impostor.
    float proxyDistanceMeters = 350.0f;
    float impostorDistanceMeters = 1600.0f;
    float cullDistanceMeters = 5000.0f;
    // Cell size used to turn a CellCoord into a world position for distance
    // selection (M7-01 uses 256 m by default).
    float cellSizeMeters = 256.0f;
};

struct HlodLevel {
    float maxDistanceMeters = 0.0f;
    std::vector<HlodVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::uint32_t sourceTriangleCount = 0;

    std::uint32_t triangleCount() const noexcept
    {
        return static_cast<std::uint32_t>(indices.size() / 3);
    }
};

struct HlodImpostor {
    std::uint32_t directionIndex = 0;
    float widthMeters = 0.0f;
    float heightMeters = 0.0f;
    float centerY = 0.0f;
    glm::vec3 right{1.0f, 0.0f, 0.0f};
    glm::vec3 up{0.0f, 1.0f, 0.0f};
    // RGBA8, row-major, top row first. Alpha 0 is empty.
    std::vector<std::uint8_t> rgba;
    std::uint32_t resolution = 0;
};

struct HlodCluster {
    CellCoord origin{};
    glm::vec3 localBoundsMin{0.0f};
    glm::vec3 localBoundsMax{0.0f};
    std::vector<HlodLevel> levels;
    std::vector<HlodImpostor> impostors;
    std::uint32_t sourceVertexCount = 0;
    std::uint32_t sourceTriangleCount = 0;
    HlodConfig config{};

    // 0 = full merged geometry, 1..n-1 = proxies, n = impostor, -1 = culled.
    int selectRepresentation(float distanceMeters) const noexcept;
    const HlodImpostor* impostorForDirection(const glm::vec3& viewDirection) const noexcept;
};

class HlodBuilder
{
public:
    // Deterministic for a given input order. Empty input produces an empty
    // cluster rather than throwing.
    static HlodCluster buildCluster(const CellCoord& origin,
                                    std::span<const HlodSourceMesh> meshes,
                                    const HlodConfig& config = {});

    // Builds one cluster per group of `cellsPerCluster x cellsPerCluster`
    // cells. Meshes are passed with their owning cell so they can be sorted
    // into the right cluster deterministically.
    struct CellMeshes {
        CellCoord cell;
        std::vector<HlodSourceMesh> meshes;
    };
    static std::vector<HlodCluster> buildWorld(std::vector<CellMeshes> cells,
                                               std::uint32_t cellsPerCluster = 2,
                                               const HlodConfig& config = {});
};

// Versioned offline binary (`GEHL` v1). The runtime loads this with
// deserialize; it never re-merges geometry.
std::vector<std::uint8_t> serializeHlod(const std::vector<HlodCluster>& clusters);
bool deserializeHlod(std::span<const std::uint8_t> bytes, std::vector<HlodCluster>& outClusters,
                     std::string* outError = nullptr);

// Picks the cluster representation for a camera position. Returns -1 when the
// cluster is outside its cull distance.
int selectHlodRepresentation(const HlodCluster& cluster, const glm::dvec3& cameraPosition) noexcept;

} // namespace ge::world
