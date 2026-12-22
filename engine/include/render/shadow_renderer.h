// engine/include/render/shadow_renderer.h
// M3-06 Shadows:
//  1. Cascaded Shadow Maps (CSM) for directional sun: 4 cascades in a 2D depth
//     array texture, practical logarithmic/uniform splits, bounding-sphere +
//     light-space texel snapping so camera motion produces ZERO shadow shimmer,
//     and hardware comparison + 9-tap Vogel/Poisson PCF.
//  2. Local Light Shadow Atlas: single 2D depth atlas subdivided into tiles for
//     shadow-casting spot and point lights.
#pragma once

#include "render/clustered_lighting.h"
#include "render/shader_system.h"
#include "rhi/rhi_device.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace ge::render
{

struct ShadowConfig {
    std::uint32_t csmResolution = 1536;
    float csmLambda = 0.78f;
    float maxShadowDistance = 90.0f;
    std::uint32_t atlasResolution = 2048;
    std::uint32_t atlasTileSize = 512; // 4x4 = 16 shadowed local lights
};

struct CascadeSlice {
    float splitDepth = 0.0f;        // positive view-space far depth of slice
    glm::mat4 viewProj{1.0f};       // camera-relative world -> clip [-1, 1]
    glm::mat4 shadowUvMatrix{1.0f}; // camera-relative world -> [0, 1] UV + depth
    float worldTexelSize = 0.0f;
};

struct ShadowDrawItem {
    const Mesh* mesh = nullptr;
    std::uint32_t lodIndex = 0;
    std::uint32_t subMeshIndex = 0;
    const Material* material = nullptr;
    std::uint32_t firstInstance = 0;
    std::uint32_t instanceCount = 1;
    glm::vec3 singleWorldCenter{0.0f};
    float singleWorldRadius = -1.0f; // > 0 enables per-cascade/atlas frustum culling
};

class ShadowRenderer
{
public:
    static constexpr std::size_t kCascadeCount = 4;

    ShadowRenderer(rhi::IDevice& device, ShaderSystem& shaders, ShadowConfig config = {});

    const ShadowConfig& config() const noexcept
    {
        return m_config;
    }

    // Computes 4 stable texel-snapped directional cascades in camera-relative
    // world space (snapping anchored to absolute double-precision `cameraWorldPos`
    // modulo texel grid so world-space shadow texels stay locked to geometry!).
    std::array<CascadeSlice, kCascadeCount>
    computeDirectionalCascades(const glm::dvec3& cameraWorldPos,
                               const glm::mat4& cameraRelativeView, float fovRadians, float aspect,
                               float nearZ, float farZ, const glm::vec3& lightDirection) const;

    // Assigns atlas tiles and computes shadowViewProj matrices for shadow-casting
    // local lights in `lights`, returning indices of lights to render this frame.
    std::vector<std::uint32_t> assignLocalLightAtlas(std::vector<GpuPointSpotLight>& lights) const;

    void renderDirectionalCascades(rhi::ICommandList& cmd,
                                   const std::array<CascadeSlice, kCascadeCount>& cascades,
                                   const rhi::IBuffer* instanceSsbo,
                                   const DefaultMaterialResources& defaultMats,
                                   const std::vector<ShadowDrawItem>& shadowCasters);

    void renderLocalShadowAtlas(rhi::ICommandList& cmd,
                                const std::vector<GpuPointSpotLight>& lights,
                                const std::vector<std::uint32_t>& shadowedIndices,
                                const rhi::IBuffer* instanceSsbo,
                                const DefaultMaterialResources& defaultMats,
                                const std::vector<ShadowDrawItem>& shadowCasters);

    rhi::ITexture* csmArrayTexture() const noexcept
    {
        return m_csmArrayTex.get();
    }
    const std::shared_ptr<rhi::ITexture>& sharedCsmArrayTexture() const noexcept
    {
        return m_csmArrayTex;
    }

    rhi::ITexture* localAtlasTexture() const noexcept
    {
        return m_atlasTex.get();
    }
    const std::shared_ptr<rhi::ITexture>& sharedLocalAtlasTexture() const noexcept
    {
        return m_atlasTex;
    }

    rhi::ISampler* shadowCompareSampler() const noexcept
    {
        return m_shadowCompareSampler.get();
    }

private:
    void executeShadowDraws(rhi::ICommandList& cmd, const glm::mat4& lightViewProj,
                            const rhi::IBuffer* instanceSsbo,
                            const DefaultMaterialResources& defaultMats,
                            const std::vector<ShadowDrawItem>& casters);

    rhi::IDevice& m_device;
    ShadowConfig m_config;

    std::shared_ptr<rhi::ITexture> m_csmArrayTex;
    std::array<std::shared_ptr<rhi::IFramebuffer>, kCascadeCount> m_csmLayerFbos;

    std::shared_ptr<rhi::ITexture> m_atlasTex;
    std::shared_ptr<rhi::IFramebuffer> m_atlasFbo;

    std::shared_ptr<rhi::ISampler> m_shadowCompareSampler;

    std::shared_ptr<ShaderVariant> m_shadowShader;
    std::shared_ptr<rhi::IPipeline> m_opaqueShadowPipeline;
    std::shared_ptr<rhi::IPipeline> m_doubleSidedShadowPipeline;

    std::int32_t m_locLightViewProj = -1;
    std::int32_t m_locAlphaCutoff = -1;
    std::int32_t m_locAlphaMaskEnable = -1;
    std::int32_t m_locBaseColorAlpha = -1;
};

} // namespace ge::render
