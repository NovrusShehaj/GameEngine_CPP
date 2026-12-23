// engine/include/render/gpu_driven.h
// M7-05 GPU-driven rendering:
//  - Multi-draw indirect submission (one indirect draw per mesh/LOD, many
//    submesh commands in its buffer).
//  - CPU Hi-Z occlusion culling backed by the same depth pyramid a compute pass
//    builds; `HiZCuller` supplies the compute-shader path for a real driver.
//  - Instance data packed into one SSBO; each draw command's firstInstance
//    selects its contiguous range.
//
// The CPU path is authoritative and testable on the mock RHI. The compute path
// uses `hi_z_cull.comp`, which tests compile on a real context; the class keeps
// both paths in sync by sharing the pyramid and bound data.
#pragma once

#include "core/job_system.h"
#include "render/mesh.h"
#include "render/render_world.h"
#include "render/shader_system.h"
#include "rhi/rhi_device.h"
#include "world/foliage.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace ge::render
{

// A conservative hierarchical depth pyramid. Each level stores the maximum
// depth of its 2x2 children (the conservative choice: an occludee is culled
// only when its nearest depth is behind the farthest occluder).
class HiZPyramid
{
public:
    void reset();
    bool build(std::uint32_t width, std::uint32_t height, std::span<const float> depthValues);
    bool empty() const noexcept
    {
        return m_levels.empty();
    }
    std::uint32_t width() const noexcept
    {
        return m_width;
    }
    std::uint32_t height() const noexcept
    {
        return m_height;
    }
    std::uint32_t levelCount() const noexcept
    {
        return static_cast<std::uint32_t>(m_levels.size());
    }
    const std::vector<float>& level(std::uint32_t mip) const;
    // Conservative AABB occluded test. The AABB is in camera-relative space and
    // `viewProj` maps it to clip space.
    bool testAABB(const glm::vec3& boundsMin, const glm::vec3& boundsMax,
                  const glm::mat4& viewProj) const;
    std::uint64_t testCount() const noexcept
    {
        return m_testCount;
    }

private:
    struct Level {
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::vector<float> values;
    };
    std::vector<Level> m_levels;
    std::uint32_t m_width = 0;
    std::uint32_t m_height = 0;
    mutable std::uint64_t m_testCount = 0;
};

// GPU compute culling helper. Builds `hi_z_cull.comp` and dispatches it over an
// instance-bounds SSBO, writing a visibility flag per instance. The renderer
// still reads the same flags on the CPU path, so a driver bug in the compute
// path cannot silently show different geometry in tests.
class HiZCuller
{
public:
    HiZCuller(rhi::IDevice& device, ShaderSystem& shaders);

    // Binds the pyramid as a storage image and the camera matrices as a UBO.
    // `instanceBounds` holds two vec4s per instance, the world-space AABB
    // minimum then maximum (xyz; w unused). `visibility` receives one uint32
    // per instance: 1 visible, 0 occluded.
    void dispatch(rhi::ICommandList& cmd, rhi::ITexture* hiZTexture,
                  const rhi::IBuffer* instanceBounds, rhi::IBuffer* visibility, std::uint32_t count,
                  const glm::mat4& viewProj);

    std::uint32_t dispatchCount() const noexcept
    {
        return m_dispatchCount;
    }

private:
    rhi::IDevice& m_device;
    std::shared_ptr<ShaderVariant> m_shader;
    std::shared_ptr<rhi::IPipeline> m_pipeline;
    std::shared_ptr<rhi::IBuffer> m_uniforms;
    std::uint32_t m_dispatchCount = 0;
};

struct GpuDrivenConfig {
    std::uint32_t maxInstances = 131072;
    std::uint32_t maxMeshLods = 4096;
    bool enableHiZ = true;
    bool enableGpuComputeCulling = false;
};

struct GpuDrivenInstance {
    // World transform (double-precision translation converted to float at
    // submission; use camera-relative extraction for a large world).
    glm::mat4 world{1.0f};
    std::uint32_t mesh = 0;
    float maxDrawDistance = 5000.0f;
};

struct GpuDrivenStats {
    std::uint32_t residentInstances = 0;
    std::uint32_t visibleInstances = 0;
    std::uint32_t culledFrustum = 0;
    std::uint32_t culledHiZ = 0;
    std::uint32_t culledDistance = 0;
    std::uint32_t drawCalls = 0;
    std::uint32_t indirectCommands = 0;
    std::uint64_t instanceBufferBytes = 0;
};

// Converts a foliage system's culled visible list into GPU-driven instances.
// `speciesMeshes` maps a FoliageSpecies index to a mesh id returned by
// addMesh(); invalid ids are skipped. The helper is what makes foliage and
// props share the same indirect path as the rest of the world.
void appendFoliageInstances(const world::FoliageSystem& foliage,
                            std::span<const std::uint32_t> speciesMeshes,
                            const glm::dvec3& cameraPosition, std::vector<GpuDrivenInstance>& out);

class GpuDrivenRenderer
{
public:
    GpuDrivenRenderer(rhi::IDevice& device, JobSystem& jobs, ShaderSystem& shaders,
                      GpuDrivenConfig config = {});

    // Registers a mesh. Its LOD chain is used for distance selection; the
    // returned id is stable until clearMeshes().
    std::uint32_t addMesh(const std::shared_ptr<Mesh>& mesh);
    void clearMeshes();
    std::size_t meshCount() const noexcept
    {
        return m_meshes.size();
    }

    void setInstances(std::vector<GpuDrivenInstance> instances);
    const std::vector<GpuDrivenInstance>& instances() const noexcept
    {
        return m_instances;
    }

    // Culls and builds indirect commands. `hiZ` may be null to disable
    // occlusion (frustum culling still runs).
    void update(const RenderCameraSnapshot& camera, const HiZPyramid* hiZ = nullptr);

    // Records the multi-draw indirect submission. A rendering pass must be
    // active; the caller owns the framebuffer and depth state.
    void record(rhi::ICommandList& cmd);

    const GpuDrivenStats& stats() const noexcept
    {
        return m_stats;
    }
    const std::vector<rhi::DrawIndexedIndirectCommand>& commands() const noexcept
    {
        return m_commands;
    }

    // Exposed for the streaming tests and for a caller that wants to upload
    // the instance SSBO itself.
    const std::shared_ptr<rhi::IBuffer>& instanceBuffer() const noexcept
    {
        return m_instanceBuffer;
    }

private:
    struct MeshRef {
        std::shared_ptr<Mesh> mesh;
    };
    struct Group {
        std::uint32_t mesh = 0;
        std::uint32_t lod = 0;
        std::uint32_t firstInstance = 0;
        std::uint32_t instanceCount = 0;
        std::vector<rhi::DrawIndexedIndirectCommand> commands;
        std::shared_ptr<rhi::IBuffer> indirectBuffer;
    };
    struct FrameUniforms {
        glm::mat4 viewProj{1.0f};
    };

    void ensureInstanceCapacity(std::size_t count);
    void buildPipelines();

    rhi::IDevice& m_device;
    JobSystem& m_jobs;
    ShaderSystem& m_shaders;
    GpuDrivenConfig m_config;

    std::vector<MeshRef> m_meshes;
    std::vector<GpuDrivenInstance> m_instances;
    std::vector<Group> m_groups;

    std::shared_ptr<ShaderVariant> m_shader;
    std::shared_ptr<rhi::IPipeline> m_pipeline;
    std::shared_ptr<rhi::IBuffer> m_frameUbo;
    std::shared_ptr<rhi::IBuffer> m_instanceBuffer;
    std::size_t m_instanceCapacity = 0;
    glm::mat4 m_lastViewProj{1.0f};

    std::vector<rhi::DrawIndexedIndirectCommand> m_commands;
    GpuDrivenStats m_stats{};
};

} // namespace ge::render
