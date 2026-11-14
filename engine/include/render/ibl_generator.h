// engine/include/render/ibl_generator.h
// M3-07 Image-Based Lighting (IBL) precomputation:
//  - Procedural HDR sky/ground/sun environment cubemap OR an equirectangular texture
//  - Diffuse Irradiance Cubemap convolution (32x32x6 RGBA16F)
//  - GGX Importance-Sampled Prefiltered Specular Environment Cubemap (128x128x6, 5 mips)
//  - Split-Sum 2D BRDF Integration LUT (256x256 RG16F)
#pragma once

#include "render/shader_system.h"
#include "rhi/rhi_device.h"

#include <glm/glm.hpp>

#include <filesystem>
#include <memory>

namespace ge::render
{

struct IblEnvironment {
    std::shared_ptr<rhi::ITexture> envCubemap;
    std::shared_ptr<rhi::ITexture> irradianceCubemap;
    std::shared_ptr<rhi::ITexture> prefilteredCubemap;
    std::shared_ptr<rhi::ITexture> brdfLut;
    std::shared_ptr<rhi::ISampler> cubemapSampler;
    std::shared_ptr<rhi::ISampler> brdfLutSampler;
    std::uint32_t prefilteredMipCount = 5;
};

class IblGenerator
{
public:
    IblGenerator(rhi::IDevice& device, ShaderSystem& shaders);

    // Generates a complete physically based sky + sun + bounce IBL environment
    // on the GPU via OpenGL 4.6 compute shaders.
    IblEnvironment
    generateProceduralSky(const glm::vec3& sunDirection = glm::vec3(-0.4f, -0.8f, -0.3f),
                          const glm::vec3& skyZenith = glm::vec3(0.16f, 0.34f, 0.72f),
                          const glm::vec3& skyHorizon = glm::vec3(0.62f, 0.74f, 0.90f),
                          const glm::vec3& groundAlbedo = glm::vec3(0.14f, 0.12f, 0.10f));

    // Precomputes the full IBL set (cubemap, irradiance, GGX prefilter, BRDF LUT)
    // from an equirectangular radiance texture, e.g. a cooked RGBA16F `.hdr`
    // texture loaded through the AssetSystem (M4-07: no .hdr parsing at runtime).
    IblEnvironment generateFromEquirectangular(std::shared_ptr<rhi::ITexture> equirectangular);

private:
    IblEnvironment precomputeFromEnvCubemap(std::shared_ptr<rhi::ITexture> envCubemap);

    rhi::IDevice& m_device;
    std::shared_ptr<ShaderVariant> m_procSkyComp;
    std::shared_ptr<ShaderVariant> m_equirectComp;
    std::shared_ptr<ShaderVariant> m_irradianceComp;
    std::shared_ptr<ShaderVariant> m_prefilterComp;
    std::shared_ptr<ShaderVariant> m_brdfLutComp;

    std::shared_ptr<rhi::IPipeline> m_procSkyPipe;
    std::shared_ptr<rhi::IPipeline> m_equirectPipe;
    std::shared_ptr<rhi::IPipeline> m_irradiancePipe;
    std::shared_ptr<rhi::IPipeline> m_prefilterPipe;
    std::shared_ptr<rhi::IPipeline> m_brdfLutPipe;
    std::shared_ptr<rhi::ITexture> m_cachedBrdfLut;
    std::shared_ptr<rhi::ISampler> m_cubemapSampler;
    std::shared_ptr<rhi::ISampler> m_lutSampler;
};

} // namespace ge::render
