// engine/include/world/terrain.h
// M7-03 Terrain: a double-precision positioned heightfield with quadtree LOD,
// material splatting, physics collision, and sculpt/paint editing.
//
// The heightfield is square and row-major: sample `(x, z)` lives at
// `heights[z * sampleCount + x]` and its world position is
// `origin + (x * spacing, height, z * spacing)`. Heights are metres relative to
// `origin.y`.
//
// LOD is a quadtree. The root patch covers the whole terrain at a coarse
// resolution; a patch subdivides while its projected error exceeds the
// threshold and its level is below `maxLod`. Leaf patches are generated with a
// sample stride and a downward skirt, so adjacent levels cannot show cracks.
//
// Splatting stores four normalised weights per sample. The renderer samples
// four albedo/normal layer textures with those weights (TerrainRenderer), while
// gameplay reads the dominant layer for footstep and tyre audio.
#pragma once

#include "assets/asset_guid.h"
#include "physics/physics_layers.h"
#include "physics/physics_world.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ge::world
{

struct TerrainSplatLayer {
    std::string name;
    assets::AssetGuid albedo;
    assets::AssetGuid normal;
    assets::AssetGuid roughness;
    // World-space UV scale: one texture repeat every `1/tiling` metres.
    float tiling = 0.05f;
};

struct TerrainConfig {
    // Number of samples per side. Must be >= 2.
    std::uint32_t sampleCount = 257;
    float sampleSpacing = 1.0f;
    // World position of sample (0, 0). Height zero lives at origin.y.
    glm::dvec3 origin{0.0};
    float minHeight = -512.0f;
    float maxHeight = 1024.0f;
    std::size_t splatLayers = 4;
};

struct TerrainRayHit {
    bool hit = false;
    float distance = 0.0f;
    glm::dvec3 position{0.0};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    std::uint32_t sampleX = 0;
    std::uint32_t sampleZ = 0;
};

class TerrainData
{
public:
    TerrainData() = default;
    explicit TerrainData(const TerrainConfig& config);

    void configure(const TerrainConfig& config);
    const TerrainConfig& config() const noexcept
    {
        return m_config;
    }
    bool valid() const noexcept;

    std::uint32_t sampleCount() const noexcept
    {
        return m_config.sampleCount;
    }
    float sampleSpacing() const noexcept
    {
        return m_config.sampleSpacing;
    }
    float widthMetres() const noexcept
    {
        return static_cast<float>(m_config.sampleCount - 1) * m_config.sampleSpacing;
    }

    float* heights() noexcept
    {
        return m_heights.data();
    }
    const float* heights() const noexcept
    {
        return m_heights.data();
    }
    std::vector<float>& heightStorage() noexcept
    {
        return m_heights;
    }
    const std::vector<float>& heightStorage() const noexcept
    {
        return m_heights;
    }

    float heightAtSample(std::uint32_t x, std::uint32_t z) const noexcept;
    void setHeightAtSample(std::uint32_t x, std::uint32_t z, float height);
    glm::vec3 normalAtSample(std::uint32_t x, std::uint32_t z) const noexcept;
    glm::dvec3 worldPositionAtSample(std::uint32_t x, std::uint32_t z) const noexcept;

    // Bilinear height and analytic normal at a world XZ position outside the
    // terrain returns the clamped edge height.
    float heightAt(const glm::dvec3& world) const noexcept;
    glm::vec3 normalAt(const glm::dvec3& world) const noexcept;

    const glm::vec4& splatAtSample(std::uint32_t x, std::uint32_t z) const noexcept;
    glm::vec4 splatAt(const glm::dvec3& world) const noexcept;
    void setSplatAtSample(std::uint32_t x, std::uint32_t z, const glm::vec4& weights);
    std::uint8_t dominantLayerAt(const glm::dvec3& world) const noexcept;

    std::vector<glm::vec4>& splatStorage() noexcept
    {
        return m_splat;
    }
    const std::vector<glm::vec4>& splatStorage() const noexcept
    {
        return m_splat;
    }

    std::vector<TerrainSplatLayer>& layers() noexcept
    {
        return m_layers;
    }
    const std::vector<TerrainSplatLayer>& layers() const noexcept
    {
        return m_layers;
    }

    // Marches the ray at half-sample steps and bisects the first sign change.
    TerrainRayHit raycast(const glm::dvec3& origin, const glm::vec3& direction,
                          float maxDistance) const;

    // Hash of heights, splat weights and layer table, for save/load equality.
    std::uint64_t stateHash() const;

private:
    std::size_t indexOf(std::uint32_t x, std::uint32_t z) const noexcept
    {
        return static_cast<std::size_t>(z) * m_config.sampleCount + x;
    }
    glm::vec2 uvForWorld(const glm::dvec3& world) const noexcept;

    TerrainConfig m_config{};
    std::vector<float> m_heights;
    std::vector<glm::vec4> m_splat;
    std::vector<TerrainSplatLayer> m_layers;
};

// ---------------------------------------------------------------------------
// Sculpt and paint (editor and runtime tools)
// ---------------------------------------------------------------------------
enum class TerrainBrushMode : std::uint8_t {
    Raise = 0,
    Lower = 1,
    Smooth = 2,
    Flatten = 3,
    Paint = 4,
};

struct TerrainBrush {
    TerrainBrushMode mode = TerrainBrushMode::Raise;
    glm::dvec3 center{0.0}; // world XZ; Y ignored
    float radius = 8.0f;
    // Raise/lower metres per application at the brush centre; paint weight
    // blend in [0, 1].
    float strength = 0.5f;
    // 0 = hard edge, 1 = smoothstep falloff to the rim.
    float falloff = 1.0f;
    // Paint layer index (clamped to the four splat channels).
    std::uint32_t layer = 0;
    // Flatten target height.
    float targetHeight = 0.0f;
};

// Applies one brush dab. Returns the number of samples changed. Deterministic
// for the same input, and does not change a sample outside the brush radius.
std::size_t applyTerrainBrush(TerrainData& terrain, const TerrainBrush& brush);

// ---------------------------------------------------------------------------
// LOD and mesh extraction
// ---------------------------------------------------------------------------
struct TerrainLodConfig {
    // The root patch resolution is this many samples per side.
    std::uint32_t rootResolution = 17;
    // Maximum quadtree depth. A leaf at depth `d` uses
    // `(sampleCount - 1) >> (maxLod - d)` steps.
    std::uint32_t maxLod = 4;
    // Projected error threshold in pixels. Larger = fewer patches.
    float maxScreenErrorPixels = 3.0f;
    // Subdivision also stops beyond this distance (metres).
    float maxDetailDistance = 1600.0f;
    // Skirt depth as a fraction of the patch's height range, at least 1 m.
    float skirtScale = 0.05f;
    float minSkirtDepth = 1.0f;
};

struct TerrainPatch {
    // Sample-space rectangle, inclusive minimum and exclusive maximum.
    std::uint32_t sampleX = 0;
    std::uint32_t sampleZ = 0;
    std::uint32_t sampleExtent = 0;
    std::uint32_t lod = 0;
    uint32_t resolution = 0;
    glm::dvec3 worldMin{0.0};
    glm::dvec3 worldMax{0.0};
    float minHeight = 0.0f;
    float maxHeight = 0.0f;

    bool operator==(const TerrainPatch&) const = default;
};

// Selects leaf patches for the camera. `viewProj` is the camera-relative
// view-projection and `cameraPosition` its world position; the selector is
// deterministic for a given camera.
std::vector<TerrainPatch> selectTerrainLodPatches(const TerrainData& terrain,
                                                  const TerrainLodConfig& config,
                                                  const glm::dvec3& cameraPosition,
                                                  const glm::mat4& viewProj,
                                                  std::uint32_t viewportHeight);

struct TerrainVertex {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec2 uv{0.0f};
    glm::vec4 splat{1.0f, 0.0f, 0.0f, 0.0f};

    bool operator==(const TerrainVertex&) const = default;
};

struct TerrainMeshData {
    std::vector<TerrainVertex> vertices;
    std::vector<std::uint32_t> indices;
    TerrainPatch patch;
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};
    std::size_t skirtVertices = 0;
};

// Extracts one patch. Positions are terrain-local floats (subtract the player
// origin or camera in double precision before calling this for a large world).
TerrainMeshData buildTerrainPatchMesh(const TerrainData& terrain,
                                      const TerrainLodConfig& config,
                                      const TerrainPatch& patch);

// Physics: creates a static Jolt HeightFieldShape matching the terrain.
// `terrain.origin` becomes the body position; heights are local. Returns 0 on
// failure (invalid sample count or an empty terrain).
std::uint32_t createTerrainPhysics(const physics::PhysicsWorld& physics,
                                   const TerrainData& terrain,
                                   physics::ObjectLayer layer = physics::ObjectLayer::Static);
// Rebuilds the shape after a sculpt. The body keeps its id and entity binding.
bool updateTerrainPhysics(const physics::PhysicsWorld& physics, std::uint32_t bodyId,
                          const TerrainData& terrain);

// Builds the flattened height array Jolt expects. Kept public so the cooker and
// tests can validate the exact bytes.
std::vector<float> terrainCollisionHeights(const TerrainData& terrain);

} // namespace ge::world
