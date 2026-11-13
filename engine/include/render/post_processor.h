// engine/include/render/post_processor.h
// M3-07 HDR Post-Processing Pipeline:
//  - Screen-Space Ambient Occlusion (SSAO) + depth-aware bilateral blur
//  - Progressive Karis-weighted HDR Bloom (downsample mip chain + tent upsample)
//  - Tone Mapping (ACES Filmic / AgX / Reinhard) with EV100 exposure
//  - Anti-Aliasing beyond MSAA: SMAA-lite morphological edge AA AND Temporal AA
//    (Halton(2,3) subpixel jitter + depth reprojection + YCoCg 3x3 variance clip)
#pragma once

#include "render/frame_graph.h"
#include "render/shader_system.h"
#include "rhi/rhi_device.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace ge::render
{

enum class ToneMapOperator : std::uint8_t { ACES = 0, AgX = 1, Reinhard = 2 };

enum class AntiAliasingMode : std::uint8_t { None = 0, SMAA = 1, TAA = 2 };

struct PostProcessSettings {
    bool enableSsao = true;
    float ssaoRadius = 0.65f;
    float ssaoBias = 0.025f;
    float ssaoIntensity = 1.15f;

    bool enableBloom = true;
    float bloomThreshold = 1.0f;
    float bloomKnee = 0.5f;
    float bloomIntensity = 0.06f;

    ToneMapOperator toneMapper = ToneMapOperator::ACES;
    float exposureEv100 = 0.0f; // linear multiplier = exp2(exposureEv100)

    AntiAliasingMode antiAliasing = AntiAliasingMode::SMAA;
    float taaFeedback = 0.88f;

    bool enableFog = true;
    glm::vec3 fogColor{0.58f, 0.68f, 0.82f};
    float fogDensity = 0.006f;
    float fogBaseHeight = 0.0f;
    float fogHeightFalloff = 0.08f;
};

class PostProcessor
{
public:
    PostProcessor(rhi::IDevice& device, ShaderSystem& shaders);

    // Subpixel projection jitter in NDC [-1/w .. +1/w] when `mode == TAA`, else (0,0).
    glm::vec2 computeCameraJitterNdc(std::uint64_t frameIndex, std::uint32_t width,
                                     std::uint32_t height, AntiAliasingMode mode) const noexcept;

    // Adds SSAO + Blur passes to `graph`, returning the single-channel AO texture handle.
    FrameGraphResourceHandle addSsaoPasses(FrameGraph& graph,
                                           FrameGraphResourceHandle resolvedDepth,
                                           const glm::mat4& proj, const glm::mat4& invProj,
                                           std::uint32_t width, std::uint32_t height,
                                           const PostProcessSettings& settings);

    // Adds Bloom + ToneMap + SMAA/TAA passes to `graph`, writing into `finalLdrTarget`
    // (or directly to `outputFramebuffer` if provided). Returns the final RGBA8 LDR
    // texture handle inside the FrameGraph.
    FrameGraphResourceHandle addPostPasses(FrameGraph& graph, FrameGraphResourceHandle hdrColor,
                                           FrameGraphResourceHandle resolvedDepth,
                                           const glm::mat4& invViewProj,
                                           const glm::mat4& prevViewProj, std::uint32_t width,
                                           std::uint32_t height,
                                           const PostProcessSettings& settings);

    void resetTemporalHistory();

private:
    void ensureFullscreenPipeline(std::shared_ptr<ShaderVariant>& shader,
                                  std::shared_ptr<rhi::IPipeline>& pipeline,
                                  rhi::TextureFormat targetFmt, const std::string& name,
                                  const char* fragSrc);

    void ensureTaaHistory(std::uint32_t width, std::uint32_t height);

    rhi::IDevice& m_device;
    ShaderSystem& m_shaders;

    std::shared_ptr<rhi::ISampler> m_linearClamp;
    std::shared_ptr<rhi::ISampler> m_nearestClamp;
    std::shared_ptr<rhi::ISampler> m_noiseRepeat;
    std::shared_ptr<rhi::ITexture> m_ssaoNoiseTex;
    std::vector<glm::vec4> m_ssaoKernel;
    std::shared_ptr<rhi::IBuffer> m_ssaoKernelUbo;

    std::shared_ptr<ShaderVariant> m_ssaoShader;
    std::shared_ptr<rhi::IPipeline> m_ssaoPipe;

    std::shared_ptr<ShaderVariant> m_ssaoBlurShader;
    std::shared_ptr<rhi::IPipeline> m_ssaoBlurPipe;

    std::shared_ptr<ShaderVariant> m_bloomDownShader;
    std::shared_ptr<rhi::IPipeline> m_bloomDownPipe;

    std::shared_ptr<ShaderVariant> m_bloomUpShader;
    std::shared_ptr<rhi::IPipeline> m_bloomUpPipe;

    std::shared_ptr<ShaderVariant> m_toneMapShader;
    std::shared_ptr<rhi::IPipeline> m_toneMapPipe;

    std::shared_ptr<ShaderVariant> m_smaaShader;
    std::shared_ptr<rhi::IPipeline> m_smaaPipe;

    std::shared_ptr<ShaderVariant> m_taaShader;
    std::shared_ptr<rhi::IPipeline> m_taaPipe;

    std::array<std::shared_ptr<rhi::ITexture>, 2> m_taaHistory{};
    std::uint32_t m_taaWriteIdx = 0;
    bool m_taaHistoryValid = false;
    std::uint32_t m_taaWidth = 0;
    std::uint32_t m_taaHeight = 0;
};

} // namespace ge::render
