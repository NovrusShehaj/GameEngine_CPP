// engine/include/render/scene_renderer.h
// M3-05, M3-06, M3-07, M3-08, M3-09 Unified Forward+ 3D Scene Renderer:
//  - Depth Prepass (1x or MSAA)
//  - Directional Cascaded Shadow Maps (4 stable cascades + PCF) & Local Shadow Atlas
//  - Compute 3D Frustum Light Clustering (up to 1,024 dynamic point/spot lights)
//  - PBR Metallic-Roughness + Normal Mapping (RGBA8 & BC5) + Split-Sum IBL + Fog
//  - MSAA Resolve -> SSAO + Blur -> Karis HDR Bloom -> ACES/AgX/Reinhard ToneMap -> SMAA/TAA
//  - Job-parallel frustum culling, LOD selection, front-to-back / back-to-front
//    draw sorting, and automatic GPU instancing from an extracted `RenderWorld`
#pragma once

#include "core/job_system.h"
#include "render/clustered_lighting.h"
#include "render/debug_draw.h"
#include "render/frame_graph.h"
#include "render/ibl_generator.h"
#include "render/material.h"
#include "render/mesh.h"
#include "render/post_processor.h"
#include "render/render_world.h"
#include "render/shader_system.h"
#include "render/shadow_renderer.h"
#include "rhi/rhi_device.h"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace ge::render
{

struct SceneRendererConfig {
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    std::uint32_t msaaSamples = 1; // 1, 2, 4, or 8
    bool drawSkybox = true;
    std::uint32_t maxInstances = 32768;
    PostProcessSettings post{};
};

struct FrameRenderStats {
    std::uint32_t totalObjects = 0;
    std::uint32_t visibleObjects = 0;
    std::uint32_t culledObjects = 0;
    std::uint32_t opaqueBatches = 0;
    std::uint32_t transparentBatches = 0;
    std::uint32_t shadowBatches = 0;
    std::uint32_t totalDrawCalls = 0;
    std::uint32_t totalInstancesDrawn = 0;
    std::uint64_t totalTriangles = 0;
    std::uint32_t activeLocalLights = 0;
    std::uint32_t shadowedLocalLights = 0;
    std::array<std::uint32_t, 4> lodObjectCounts{0, 0, 0, 0};

    double cpuCullAndBatchMs = 0.0;
    double cpuFrameGraphRecordMs = 0.0;
    double totalGpuMs = 0.0;

    std::vector<PassTiming> passTimings;
    rhi::StateCacheStats rhiCacheStats{};
};

struct alignas(16) GpuInstanceData {
    glm::mat4 model{1.0f};
    glm::mat4 prevModel{1.0f};
    glm::mat4 normalMatrix{1.0f};
};

class SceneRenderer
{
public:
    SceneRenderer(rhi::IDevice& device, JobSystem& jobs, SceneRendererConfig config = {});

    void resize(std::uint32_t width, std::uint32_t height);
    void setMsaaSamples(std::uint32_t samples);

    SceneRendererConfig& config() noexcept
    {
        return m_config;
    }
    const SceneRendererConfig& config() const noexcept
    {
        return m_config;
    }

    PostProcessSettings& postSettings() noexcept
    {
        return m_config.post;
    }
    const PostProcessSettings& postSettings() const noexcept
    {
        return m_config.post;
    }

    ShaderSystem& shaders() noexcept
    {
        return m_shaders;
    }
    ShadowRenderer& shadowRenderer() noexcept
    {
        return m_shadows;
    }
    ClusteredLightManager& clusteredLights() noexcept
    {
        return m_clusteredLights;
    }
    DebugDraw& debugDraw() noexcept
    {
        return m_debugDraw;
    }
    const DefaultMaterialResources& defaultMaterials() const noexcept
    {
        return m_defaultMaterials;
    }

    void setEnvironment(IblEnvironment env);
    const IblEnvironment& environment() const noexcept
    {
        return m_iblEnv;
    }

    // Renders an extracted `RenderWorld` snapshot into `outputFramebuffer`
    // (`nullptr` presents to the default window backbuffer).
    void renderFrame(const RenderWorld& world, rhi::IFramebuffer* outputFramebuffer = nullptr);

    const FrameRenderStats& lastFrameStats() const noexcept
    {
        return m_stats;
    }

private:
    struct alignas(16) FrameUniformBlock {
        glm::mat4 view{1.0f};
        glm::mat4 proj{1.0f};
        glm::mat4 viewProj{1.0f};
        glm::mat4 invProj{1.0f};
        glm::mat4 invViewProj{1.0f};
        glm::mat4 prevViewProj{1.0f};
        glm::vec4 screenAndCluster{1280.0f, 720.0f, 0.1f, 250.0f};
        glm::ivec4 clusterGridAndCounts{16, 9, 24, 0};
        glm::vec4 clusterScaleBias{1.0f, 0.0f, 0.0f, 0.0f};
        glm::vec4 sunDirectionAndIntensity{0.0f, 1.0f, 0.0f, 0.0f};
        glm::vec4 sunColorAndShadow{1.0f, 1.0f, 1.0f, 0.0f};
        std::array<glm::mat4, 4> cascadeShadowUv{glm::mat4(1.0f), glm::mat4(1.0f), glm::mat4(1.0f),
                                                 glm::mat4(1.0f)};
        glm::vec4 cascadeSplits{10.0f, 30.0f, 70.0f, 120.0f};
        glm::vec4 fogColorAndDensity{0.58f, 0.68f, 0.82f, 0.006f};
        glm::vec4 fogHeightAndParams{0.0f, 0.08f, 0.0f, 1.0f};
        glm::vec4 iblAndShadowParams{1.0f, 1.0f, 0.002f, 1.5f};
    };

    struct InstancedBatch {
        const Mesh* mesh = nullptr;
        std::uint32_t lodIndex = 0;
        std::uint32_t subMeshIndex = 0;
        Material* material = nullptr;
        std::uint32_t firstInstance = 0;
        std::uint32_t instanceCount = 0;
    };

    void buildPipelines();
    void ensureInstanceCapacity(std::size_t requiredInstances);

    rhi::IDevice& m_device;
    JobSystem& m_jobs;
    SceneRendererConfig m_config;

    ShaderSystem m_shaders;
    TransientResourcePool m_transientPool;
    FrameGraph m_frameGraph;
    DefaultMaterialResources m_defaultMaterials;
    Material m_fallbackMaterial{"FallbackPBR"};
    ClusteredLightManager m_clusteredLights;
    ShadowRenderer m_shadows;
    IblGenerator m_iblGen;
    IblEnvironment m_iblEnv;
    PostProcessor m_post;
    DebugDraw m_debugDraw;

    std::shared_ptr<rhi::IBuffer> m_frameUbo;
    std::shared_ptr<rhi::IBuffer> m_instanceSsbo;
    std::size_t m_instanceCapacity = 0;

    std::shared_ptr<ShaderVariant> m_depthPrepassShader;
    std::shared_ptr<rhi::IPipeline> m_depthPrepassBackPipe;
    std::shared_ptr<rhi::IPipeline> m_depthPrepassNonePipe;

    std::shared_ptr<ShaderVariant> m_pbrForwardShader;
    std::shared_ptr<ShaderVariant> m_pbrForwardMaskShader;
    std::shared_ptr<rhi::IPipeline> m_pbrOpaqueBackPipe;
    std::shared_ptr<rhi::IPipeline> m_pbrOpaqueNonePipe;
    std::shared_ptr<rhi::IPipeline> m_pbrMaskBackPipe;
    std::shared_ptr<rhi::IPipeline> m_pbrMaskNonePipe;
    std::shared_ptr<rhi::IPipeline> m_pbrBlendBackPipe;
    std::shared_ptr<rhi::IPipeline> m_pbrBlendNonePipe;

    std::shared_ptr<ShaderVariant> m_skyboxShader;
    std::shared_ptr<rhi::IPipeline> m_skyboxPipe;
    std::shared_ptr<Mesh> m_skyCube;

    std::shared_ptr<ShaderVariant> m_presentBlitShader;
    std::shared_ptr<rhi::IPipeline> m_presentBlitPipe;
    std::shared_ptr<rhi::ISampler> m_presentSampler;

    glm::mat4 m_prevUnjitteredViewProj{1.0f};
    WorldPosition m_prevCameraWorldPosition{0.0};
    bool m_hasPrevViewProj = false;
    std::uint64_t m_frameIndex = 0;
    FrameRenderStats m_stats{};
};

} // namespace ge::render
