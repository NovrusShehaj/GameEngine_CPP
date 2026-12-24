// engine/include/render/terrain_renderer.h
// M7-03 terrain draw path: quadtree patch extraction, camera-relative vertex
// positions, and four-layer material splatting.
#pragma once

#include "render/render_world.h"
#include "render/shader_system.h"
#include "rhi/rhi_device.h"
#include "world/terrain.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

namespace ge::render
{

struct TerrainRenderStats {
    std::uint32_t patches = 0;
    std::uint32_t drawCalls = 0;
    std::uint64_t triangles = 0;
    std::uint64_t verticesUploaded = 0;
    std::uint32_t cacheHits = 0;
    // Times the terrain content was hashed: once per render(), whatever the
    // patch count.
    std::uint32_t contentHashes = 0;
};

class TerrainRenderer
{
public:
    TerrainRenderer(rhi::IDevice& device, ShaderSystem& shaders);
    ~TerrainRenderer();

    // Draws the terrain into the currently active render pass. The four
    // albedo textures are the splat layers; null entries use a white fallback.
    void render(rhi::ICommandList& cmd, const world::TerrainData& terrain,
                const world::TerrainLodConfig& lod, const RenderCameraSnapshot& camera,
                const std::array<rhi::ITexture*, 4>& albedoTextures, std::uint32_t viewportHeight);

    const TerrainRenderStats& stats() const noexcept
    {
        return m_stats;
    }
    void invalidateCache();

private:
    struct PatchKey {
        std::uint32_t sampleX = 0;
        std::uint32_t sampleZ = 0;
        std::uint32_t extent = 0;
        std::uint32_t lod = 0;
        auto operator<=>(const PatchKey&) const = default;
    };
    struct PatchBuffers {
        std::shared_ptr<rhi::IBuffer> vertices;
        std::shared_ptr<rhi::IBuffer> indices;
        std::uint32_t indexCount = 0;
        std::uint64_t stateHash = 0;
    };

    PatchBuffers* ensurePatch(const world::TerrainData& terrain, const world::TerrainLodConfig& lod,
                              const world::TerrainPatch& patch);
    void buildPipelines();

    rhi::IDevice& m_device;
    ShaderSystem& m_shaders;
    std::shared_ptr<ShaderVariant> m_shader;
    std::shared_ptr<rhi::IPipeline> m_pipeline;
    std::shared_ptr<rhi::IBuffer> m_uniforms;
    std::shared_ptr<rhi::ITexture> m_white;
    std::shared_ptr<rhi::ISampler> m_sampler;
    std::map<PatchKey, PatchBuffers> m_cache;
    TerrainRenderStats m_stats{};
    std::uint64_t m_terrainHash = 0;
};

} // namespace ge::render
