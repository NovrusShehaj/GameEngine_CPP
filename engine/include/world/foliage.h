// engine/include/world/foliage.h
// M7-04 foliage and prop instancing with CPU culling and GPU-cull input.
//
// The foliage system owns per-cell instance lists, culls them against a camera
// frustum and distance, chooses a mesh LOD, and emits tightly packed
// `FoliageDrawInstance` records. `render::GpuDrivenRenderer` consumes those
// records for Hi-Z culling and indirect drawing; the CPU path here also serves
// the headless server and the tests, where there is no GPU.
#pragma once

#include "world/world_partition.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace ge::world
{

struct FoliageSpecies {
    std::string name = "species";
    // Distances at which each LOD takes over. `lodDistances[0]` is the full
    // mesh range; use <= 0 to disable a LOD.
    glm::vec4 lodDistances{120.0f, 300.0f, 700.0f, 1600.0f};
    float cullDistance = 1800.0f;
    float windAmplitude = 0.08f;
    float densityScale = 1.0f;
    float boundingRadius = 2.0f;
    std::uint32_t meshLodCount = 4;
};

struct FoliageInstance {
    glm::dvec3 position{0.0};
    float yawRadians = 0.0f;
    float scale = 1.0f;
    std::uint32_t species = 0;
    std::uint32_t randomSeed = 0;
};

struct FoliageDrawInstance {
    glm::mat4 cameraRelativeModel{1.0f};
    glm::vec3 cameraRelativeCenter{0.0f};
    float worldRadius = 1.0f;
    std::uint32_t species = 0;
    std::uint32_t lod = 0;
    float distanceMeters = 0.0f;
    std::uint32_t instanceIndex = 0;
};

struct FoliageCell {
    CellCoord coord{};
    std::vector<FoliageInstance> instances;
};

struct FoliageConfig {
    std::uint32_t maxInstancesPerCell = 8192;
    std::uint32_t maxVisibleInstances = 65536;
    bool cullBackFacing = true;
    float lodBias = 0.0f;
};

struct FoliageStats {
    std::uint32_t residentInstances = 0;
    std::uint32_t culledByFrustum = 0;
    std::uint32_t culledByDistance = 0;
    std::uint32_t drawnInstances = 0;
    std::uint32_t residentCells = 0;
    std::uint64_t instanceBufferBytes = 0;
};

class FoliageSystem
{
public:
    explicit FoliageSystem(FoliageConfig config = {});

    void configure(FoliageConfig config)
    {
        m_config = config;
    }
    const FoliageConfig& config() const noexcept
    {
        return m_config;
    }

    void addSpecies(FoliageSpecies species);
    const std::vector<FoliageSpecies>& species() const noexcept
    {
        return m_species;
    }

    // Adds or replaces one cell. Instances are clamped to the per-cell cap.
    void addCell(FoliageCell cell);
    void removeCell(const CellCoord& coord);
    bool hasCell(const CellCoord& coord) const;
    std::size_t cellCount() const noexcept
    {
        return m_cells.size();
    }
    const FoliageCell* findCell(const CellCoord& coord) const;

    // Culls with the camera-relative view-projection (D-13). `cameraPosition`
    // is used for distance and to convert instance positions to camera-relative
    // float matrices. Deterministic for a given camera.
    void update(const glm::dvec3& cameraPosition, const glm::mat4& cameraRelativeViewProj);

    const std::vector<FoliageDrawInstance>& visibleInstances() const noexcept
    {
        return m_visible;
    }
    const FoliageStats& stats() const noexcept
    {
        return m_stats;
    }

    // Builds a stable per-species instance batch (first/count) for indirect
    // draw recording.
    struct Batch {
        std::uint32_t species = 0;
        std::uint32_t lod = 0;
        std::uint32_t firstInstance = 0;
        std::uint32_t instanceCount = 0;
    };
    const std::vector<Batch>& batches() const noexcept
    {
        return m_batches;
    }

    std::uint64_t stateHash() const;

private:
    FoliageConfig m_config;
    std::vector<FoliageSpecies> m_species;
    std::map<CellCoord, FoliageCell> m_cells;
    std::vector<FoliageDrawInstance> m_visible;
    std::vector<Batch> m_batches;
    FoliageStats m_stats{};
};

} // namespace ge::world
