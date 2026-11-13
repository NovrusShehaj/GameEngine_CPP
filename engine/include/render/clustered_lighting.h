// engine/include/render/clustered_lighting.h
// M3-05 Clustered Forward+ Light Culling (D-05):
//  - Logarithmic 3D frustum cluster grid (16 x 9 x 24 = 3,456 clusters)
//  - Persistent/GPU SSBO upload for up to 1,024 dynamic point & spot lights
//  - OpenGL 4.6 compute shader (`cluster_cull.comp`) assigning active lights to
//    view-space cluster AABBs in parallel
#pragma once

#include "render/gltf_importer.h"
#include "render/shader_system.h"
#include "rhi/rhi_device.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <vector>

namespace ge::render
{

// std430 GPU representation of one point or spot light (SSBO binding = 1).
struct alignas(16) GpuPointSpotLight {
    glm::vec4 posAndRange{0.0f, 0.0f, 0.0f, 10.0f};   // xyz = camera-relative pos, w = range
    glm::vec4 viewPosAndType{0.0f, 0.0f, 0.0f, 1.0f}; // xyz = view-space pos, w = 1(point)/2(spot)
    glm::vec4 colorAndIntensity{1.0f, 1.0f, 1.0f, 1.0f}; // xyz = linear RGB, w = intensity
    glm::vec4 dirAndInnerCos{0.0f, -1.0f, 0.0f, 0.9f}; // xyz = camera-rel spot dir, w = cos(inner)
    glm::vec4 viewDirAndOuterCos{0.0f, -1.0f, 0.0f, 0.8f}; // xyz = view spot dir, w = cos(outer)
    glm::vec4 shadowAtlasRect{0.0f, 0.0f, 0.0f, 0.0f}; // xy = uvOffset, zw = uvScale (z<=0: none)
    glm::mat4 shadowViewProj{1.0f}; // camera-rel world -> biased [0,1] shadow UVZ
};

struct ClusterGridConfig {
    std::uint32_t tilesX = 16;
    std::uint32_t tilesY = 9;
    std::uint32_t slicesZ = 24;
    std::uint32_t maxLights = 1024;
    std::uint32_t maxLightsPerCluster = 128;

    constexpr std::uint32_t totalClusters() const noexcept
    {
        return tilesX * tilesY * slicesZ;
    }
};

class ClusteredLightManager
{
public:
    ClusteredLightManager(rhi::IDevice& device, ShaderSystem& shaders,
                          ClusterGridConfig config = {});

    const ClusterGridConfig& config() const noexcept
    {
        return m_config;
    }

    // Uploads the current frame's active point & spot lights to SSBO.
    void uploadLights(const std::vector<GpuPointSpotLight>& lights);

    // Dispatches compute shader to populate cluster grid & index list SSBOs.
    void dispatchClusterCull(rhi::ICommandList& cmd, const glm::mat4& invProj, float nearZ,
                             float farZ, std::uint32_t screenWidth, std::uint32_t screenHeight);

    // Binds LightSSBO (slot 1), ClusterGridSSBO (slot 2), ClusterIndexSSBO (slot 3).
    void bindForShading(rhi::ICommandList& cmd) const;

    std::uint32_t activeLightCount() const noexcept
    {
        return m_activeLightCount;
    }

    glm::vec2 computeLogDepthScaleBias(float nearZ, float farZ) const noexcept;

    // Reads back `{offset, count}` pairs for verification tests on GPU/llvmpipe.
    std::vector<glm::uvec2> readbackClusterGrid() const;

private:
    rhi::IDevice& m_device;
    ClusterGridConfig m_config;
    std::shared_ptr<ShaderVariant> m_cullShader;
    std::shared_ptr<rhi::IPipeline> m_cullPipeline;

    std::shared_ptr<rhi::IBuffer> m_lightSsbo;
    std::shared_ptr<rhi::IBuffer> m_clusterGridSsbo;
    std::shared_ptr<rhi::IBuffer> m_lightIndexSsbo;

    std::int32_t m_locInvProj = -1;
    std::int32_t m_locNearFar = -1;
    std::int32_t m_locGridDims = -1;
    std::int32_t m_locLightCount = -1;

    std::uint32_t m_activeLightCount = 0;
};

} // namespace ge::render
