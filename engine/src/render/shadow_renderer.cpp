// engine/src/render/shadow_renderer.cpp
// M3-06 Cascaded Shadow Maps (4 stable texel-snapped cascades + PCF) and Local
// Light Shadow Atlas implementation.
#include "render/shadow_renderer.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>

namespace ge::render
{

namespace
{

const char* kShadowVertGlsl = R"(#version 460 core
layout(location = 0) in vec3 aPosition;
layout(location = 3) in vec2 aUV;

struct InstanceData {
    mat4 model;
    mat4 prevModel;
    mat4 normalMatrix;
};

layout(std430, binding = 0) readonly buffer InstanceBuffer {
    InstanceData instances[];
};

uniform mat4 uLightViewProj;

out vec2 vUV;

void main() {
    vUV = aUV;
    mat4 model = instances[gl_BaseInstance + gl_InstanceID].model;
    gl_Position = uLightViewProj * (model * vec4(aPosition, 1.0));
}
)";

const char* kShadowFragGlsl = R"(#version 460 core
layout(binding = 0) uniform sampler2D uBaseColorTex;

uniform int uAlphaMaskEnable;
uniform float uAlphaCutoff;
// baseColorFactor.a, as in the forward and depth-prepass alpha tests.
uniform float uBaseColorAlpha;

in vec2 vUV;

void main() {
    if (uAlphaMaskEnable != 0) {
        float a = texture(uBaseColorTex, vUV).a * uBaseColorAlpha;
        if (a < uAlphaCutoff) {
            discard;
        }
    }
}
)";

glm::mat4 makeBiasUvMatrix()
{
    glm::mat4 bias(1.0f);
    bias[0][0] = 0.5f;
    bias[1][1] = 0.5f;
    bias[2][2] = 0.5f;
    bias[3][0] = 0.5f;
    bias[3][1] = 0.5f;
    bias[3][2] = 0.5f;
    return bias;
}

} // namespace

ShadowRenderer::ShadowRenderer(rhi::IDevice& device, ShaderSystem& shaders, ShadowConfig config)
    : m_device(device), m_config(config)
{
    // 1. 4-layer 2D Depth Array for Cascaded Shadow Maps
    rhi::TextureDesc csmDesc;
    csmDesc.dimension = rhi::TextureDimension::Tex2DArray;
    csmDesc.format = rhi::TextureFormat::DEPTH32F;
    csmDesc.width = m_config.csmResolution;
    csmDesc.height = m_config.csmResolution;
    csmDesc.arrayLayers = static_cast<std::uint32_t>(kCascadeCount);
    csmDesc.mipLevels = 1;
    csmDesc.usage = rhi::TextureUsage::DepthStencilAttachment | rhi::TextureUsage::Sampled;
    csmDesc.debugName = "Shadow:CSM_DepthArray";
    m_csmArrayTex = m_device.createTexture(csmDesc);

    for (std::size_t i = 0; i < kCascadeCount; ++i) {
        rhi::FramebufferDesc fbDesc;
        fbDesc.hasDepth = true;
        fbDesc.depthAttachment.texture = m_csmArrayTex;
        fbDesc.depthAttachment.mipLevel = 0;
        fbDesc.depthAttachment.layer = static_cast<std::uint32_t>(i);
        fbDesc.depthAttachment.attachSingleLayer = true;
        fbDesc.width = m_config.csmResolution;
        fbDesc.height = m_config.csmResolution;
        fbDesc.debugName = "Shadow:CSM_LayerFBO_" + std::to_string(i);
        m_csmLayerFbos[i] = m_device.createFramebuffer(fbDesc);
    }

    // 2. Local Light Shadow Atlas
    rhi::TextureDesc atlasDesc;
    atlasDesc.dimension = rhi::TextureDimension::Tex2D;
    atlasDesc.format = rhi::TextureFormat::DEPTH32F;
    atlasDesc.width = m_config.atlasResolution;
    atlasDesc.height = m_config.atlasResolution;
    atlasDesc.mipLevels = 1;
    atlasDesc.usage = rhi::TextureUsage::DepthStencilAttachment | rhi::TextureUsage::Sampled;
    atlasDesc.debugName = "Shadow:LocalAtlasDepth";
    m_atlasTex = m_device.createTexture(atlasDesc);

    rhi::FramebufferDesc atlasFbDesc;
    atlasFbDesc.hasDepth = true;
    atlasFbDesc.depthAttachment.texture = m_atlasTex;
    atlasFbDesc.width = m_config.atlasResolution;
    atlasFbDesc.height = m_config.atlasResolution;
    atlasFbDesc.debugName = "Shadow:LocalAtlasFBO";
    m_atlasFbo = m_device.createFramebuffer(atlasFbDesc);

    // 3. Hardware bilinear shadow-comparison sampler (`sampler2DArrayShadow` / `sampler2DShadow`)
    rhi::SamplerDesc sampDesc;
    sampDesc.minFilter = rhi::FilterMode::Linear;
    sampDesc.magFilter = rhi::FilterMode::Linear;
    sampDesc.useMipmaps = false;
    sampDesc.wrapU = rhi::WrapMode::ClampToBorder;
    sampDesc.wrapV = rhi::WrapMode::ClampToBorder;
    sampDesc.wrapW = rhi::WrapMode::ClampToEdge;
    sampDesc.borderColor = {1.0f, 1.0f, 1.0f, 1.0f}; // outside frustum = lit (depth 1.0)
    sampDesc.compareEnable = true;
    sampDesc.compareOp = rhi::CompareOp::LessEqual;
    sampDesc.debugName = "Shadow:CompareSamplerPCF";
    m_shadowCompareSampler = m_device.createSampler(sampDesc);

    // 4. Depth-only shadow caster pipelines (with depthClamp + slope-scaled bias)
    m_shadowShader =
        shaders.compileGraphicsFromSource("ShadowDepthPass", kShadowVertGlsl, kShadowFragGlsl);
    m_locLightViewProj = m_shadowShader->uniformLocation("uLightViewProj");
    m_locAlphaCutoff = m_shadowShader->uniformLocation("uAlphaCutoff");
    m_locAlphaMaskEnable = m_shadowShader->uniformLocation("uAlphaMaskEnable");
    m_locBaseColorAlpha = m_shadowShader->uniformLocation("uBaseColorAlpha");

    rhi::GraphicsPipelineDesc pipeDesc;
    pipeDesc.shader = m_shadowShader->sharedProgram();
    pipeDesc.vertexLayout = Vertex::layout();
    pipeDesc.topology = rhi::PrimitiveTopology::Triangles;
    pipeDesc.raster.cullMode = rhi::CullMode::Back;
    pipeDesc.raster.depthClampEnable = true;
    pipeDesc.raster.depthBiasEnable = true;
    pipeDesc.raster.depthBiasConstantFactor = 3.5f;
    pipeDesc.raster.depthBiasSlopeFactor = 3.5f;
    pipeDesc.depthStencil.depthTestEnable = true;
    pipeDesc.depthStencil.depthWriteEnable = true;
    pipeDesc.depthStencil.depthCompareOp = rhi::CompareOp::LessEqual;
    pipeDesc.blend.blendEnable = false;
    pipeDesc.blend.colorWriteR = false;
    pipeDesc.blend.colorWriteG = false;
    pipeDesc.blend.colorWriteB = false;
    pipeDesc.blend.colorWriteA = false;
    pipeDesc.debugName = "Pipeline:ShadowDepthOpaque";
    m_opaqueShadowPipeline = m_device.createGraphicsPipeline(pipeDesc);

    pipeDesc.raster.cullMode = rhi::CullMode::None;
    pipeDesc.debugName = "Pipeline:ShadowDepthDoubleSided";
    m_doubleSidedShadowPipeline = m_device.createGraphicsPipeline(pipeDesc);
}

std::array<CascadeSlice, ShadowRenderer::kCascadeCount> ShadowRenderer::computeDirectionalCascades(
    const glm::dvec3& cameraWorldPos, const glm::mat4& cameraRelativeView, float fovRadians,
    float aspect, float nearZ, float farZ, const glm::vec3& lightDirection) const
{
    std::array<CascadeSlice, kCascadeCount> out{};

    const float cNear = std::max(0.05f, nearZ);
    const float cFar = std::max(cNear + 1.0f, std::min(farZ, m_config.maxShadowDistance));
    const float ratio = cFar / cNear;
    const float range = cFar - cNear;

    std::array<float, kCascadeCount + 1> splits{};
    splits[0] = cNear;
    for (std::size_t i = 1; i <= kCascadeCount; ++i) {
        const float p = static_cast<float>(i) / static_cast<float>(kCascadeCount);
        const float logSplit = cNear * std::pow(ratio, p);
        const float uniSplit = cNear + range * p;
        splits[i] = m_config.csmLambda * (logSplit - uniSplit) + uniSplit;
    }

    const glm::vec3 sunDir = glm::normalize(lightDirection); // direction rays travel
    const glm::vec3 upAxis =
        std::abs(sunDir.y) > 0.98f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
    // Pure rotation matrix into light space (anchored at world origin conceptually)
    const glm::mat4 lightRot = glm::lookAt(glm::vec3(0.0f), sunDir, upAxis);
    const glm::mat4 biasMat = makeBiasUvMatrix();

    for (std::size_t c = 0; c < kCascadeCount; ++c) {
        const float sliceNear = splits[c];
        const float sliceFar = splits[c + 1];

        const glm::mat4 sliceProj = glm::perspective(fovRadians, aspect, sliceNear, sliceFar);
        const glm::mat4 invSliceVp = glm::inverse(sliceProj * cameraRelativeView);

        // Unproject the 8 NDC corners into camera-relative world space
        std::array<glm::vec3, 8> corners{};
        std::size_t idx = 0;
        for (int z = 0; z < 2; ++z) {
            for (int y = 0; y < 2; ++y) {
                for (int x = 0; x < 2; ++x) {
                    const glm::vec4 pt = invSliceVp * glm::vec4(x ? 1.0f : -1.0f, y ? 1.0f : -1.0f,
                                                                z ? 1.0f : -1.0f, 1.0f);
                    corners[idx++] = glm::vec3(pt) / pt.w;
                }
            }
        }

        glm::vec3 frustumCenterRel(0.0f);
        for (const glm::vec3& pt : corners) {
            frustumCenterRel += pt;
        }
        frustumCenterRel *= (1.0f / 8.0f);

        float radius = 0.0f;
        for (const glm::vec3& pt : corners) {
            radius = std::max(radius, glm::length(pt - frustumCenterRel));
        }
        // Quantize bounding-sphere radius so camera rotation never alters texel scale!
        radius = std::ceil(radius * 16.0f) / 16.0f;

        const float worldUnitsPerTexel =
            (2.0f * radius) / static_cast<float>(m_config.csmResolution);

        // Anchor texel snapping in ABSOLUTE double-precision light space so moving
        // `cameraWorldPos` smoothly shifts camera-relative bounds without swimming!
        const glm::dvec3 absCenterWorld = cameraWorldPos + glm::dvec3(frustumCenterRel);
        const glm::dmat3 lightRotD(lightRot);
        const glm::dvec3 absCenterLight = lightRotD * absCenterWorld;

        const double step = static_cast<double>(worldUnitsPerTexel);
        const double snappedLightX = std::floor(absCenterLight.x / step) * step;
        const double snappedLightY = std::floor(absCenterLight.y / step) * step;

        const glm::dvec3 camLight = lightRotD * cameraWorldPos;
        const float relLightCenterX = static_cast<float>(snappedLightX - camLight.x);
        const float relLightCenterY = static_cast<float>(snappedLightY - camLight.y);
        const float relLightCenterZ = static_cast<float>(absCenterLight.z - camLight.z);

        // Extend Z pull-back to capture tall off-frustum casters behind the slice
        const float zExtent = std::max(radius * 2.5f, 35.0f);
        const glm::mat4 lightOrtho = glm::ortho(
            relLightCenterX - radius, relLightCenterX + radius, relLightCenterY - radius,
            relLightCenterY + radius, -relLightCenterZ - zExtent, -relLightCenterZ + zExtent);

        out[c].splitDepth = sliceFar;
        out[c].viewProj = lightOrtho * lightRot;
        out[c].shadowUvMatrix = biasMat * out[c].viewProj;
        out[c].worldTexelSize = worldUnitsPerTexel;
    }

    return out;
}

std::vector<std::uint32_t>
ShadowRenderer::assignLocalLightAtlas(std::vector<GpuPointSpotLight>& lights) const
{
    std::vector<std::uint32_t> assigned;
    const std::uint32_t tilesPerAxis =
        std::max(1u, m_config.atlasResolution / std::max(64u, m_config.atlasTileSize));
    const std::uint32_t maxTiles = tilesPerAxis * tilesPerAxis;
    const float invTiles = 1.0f / static_cast<float>(tilesPerAxis);
    const glm::mat4 biasMat = makeBiasUvMatrix();

    std::uint32_t nextTile = 0;
    for (std::uint32_t i = 0; i < lights.size(); ++i) {
        GpuPointSpotLight& l = lights[i];
        if (l.shadowAtlasRect.z <= 0.0f || nextTile >= maxTiles) {
            l.shadowAtlasRect = glm::vec4(0.0f);
            continue;
        }

        const std::uint32_t tileX = nextTile % tilesPerAxis;
        const std::uint32_t tileY = nextTile / tilesPerAxis;
        ++nextTile;

        l.shadowAtlasRect = glm::vec4(static_cast<float>(tileX) * invTiles,
                                      static_cast<float>(tileY) * invTiles, invTiles, invTiles);

        const glm::vec3 pos(l.posAndRange);
        const float range = std::max(0.5f, l.posAndRange.w);
        glm::vec3 dir = glm::normalize(glm::vec3(l.dirAndInnerCos));
        if (glm::length(dir) < 1e-4f) {
            dir = glm::vec3(0.0f, -1.0f, 0.0f);
        }
        const glm::vec3 up =
            std::abs(dir.y) > 0.98f ? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);

        // Spot lights use their outer cone; point lights cast a wide 110-deg downward/directed cone
        // into their atlas tile.
        const bool isSpot = l.viewPosAndType.w > 1.5f;
        const float outerHalfAngle =
            isSpot ? std::acos(std::clamp(l.viewDirAndOuterCos.w, -0.99f, 0.99f))
                   : glm::radians(55.0f);
        const float fov =
            std::clamp(outerHalfAngle * 2.05f, glm::radians(15.0f), glm::radians(150.0f));

        const glm::mat4 view = glm::lookAt(pos, pos + dir, up);
        const glm::mat4 proj = glm::perspective(fov, 1.0f, 0.1f, range);
        // Bake tile UV scale+offset right into shadowViewProj, or keep [0,1] UV and apply rect in
        // shader. Keeping [0,1] clip-biased UVZ here lets the fragment shader clamp inside [0,1]
        // before remapping into `shadowAtlasRect` so neighboring tiles never bleed!
        l.shadowViewProj = biasMat * (proj * view);
        assigned.push_back(i);
    }

    return assigned;
}

void ShadowRenderer::executeShadowDraws(rhi::ICommandList& cmd, const glm::mat4& lightViewProj,
                                        const rhi::IBuffer* instanceSsbo,
                                        const DefaultMaterialResources& defaultMats,
                                        const std::vector<ShadowDrawItem>& casters)
{
    if (casters.empty() || instanceSsbo == nullptr) {
        return;
    }

    std::array<glm::vec4, 6> frustumPlanes{};
    {
        const glm::mat4 t = glm::transpose(lightViewProj);
        frustumPlanes[0] = t[3] + t[0];
        frustumPlanes[1] = t[3] - t[0];
        frustumPlanes[2] = t[3] + t[1];
        frustumPlanes[3] = t[3] - t[1];
        frustumPlanes[4] = t[3] + t[2];
        frustumPlanes[5] = t[3] - t[2];
        for (glm::vec4& p : frustumPlanes) {
            const float len = glm::length(glm::vec3(p));
            if (len > 1e-6f) {
                p /= len;
            }
        }
    }

    cmd.bindStorageBuffer(0, instanceSsbo);
    const rhi::IPipeline* activePipe = nullptr;

    for (const ShadowDrawItem& item : casters) {
        if (item.mesh == nullptr || item.instanceCount == 0) {
            continue;
        }
        if (item.instanceCount == 1 && item.singleWorldRadius > 0.0f) {
            bool inside = true;
            for (std::size_t pi = 0; pi < 4; ++pi) { // test left/right/bottom/top ortho planes
                if (glm::dot(glm::vec3(frustumPlanes[pi]), item.singleWorldCenter) +
                        frustumPlanes[pi].w <
                    -item.singleWorldRadius) {
                    inside = false;
                    break;
                }
            }
            if (!inside) {
                continue;
            }
        }
        const MeshLodGpu& lod = item.mesh->lod(item.lodIndex);
        if (item.subMeshIndex >= lod.subMeshes.size()) {
            continue;
        }
        const SubMesh& sm = lod.subMeshes[item.subMeshIndex];
        const bool doubleSided =
            item.material != nullptr &&
            (item.material->doubleSided || item.material->alphaMode == AlphaMode::Mask);
        const rhi::IPipeline* desiredPipe =
            doubleSided ? m_doubleSidedShadowPipeline.get() : m_opaqueShadowPipeline.get();

        if (activePipe != desiredPipe) {
            cmd.bindPipeline(desiredPipe);
            cmd.setUniformMat4(m_locLightViewProj, lightViewProj);
            activePipe = desiredPipe;
        }

        const bool isMasked =
            item.material != nullptr && item.material->alphaMode == AlphaMode::Mask;
        cmd.setUniformInt(m_locAlphaMaskEnable, isMasked ? 1 : 0);
        if (isMasked) {
            cmd.setUniformFloat(m_locAlphaCutoff, item.material->alphaCutoff);
            cmd.setUniformFloat(m_locBaseColorAlpha, item.material->baseColorFactor.a);
            const rhi::ITexture* tex = item.material->baseColorTexture
                                           ? item.material->baseColorTexture.get()
                                           : defaultMats.whiteSrgb.get();
            cmd.bindTexture(0, tex, defaultMats.linearRepeatAniso.get());
        }

        cmd.bindVertexBuffer(0, lod.vertexBuffer.get(), 0, sizeof(Vertex));
        cmd.bindIndexBuffer(lod.indexBuffer.get(), rhi::IndexType::UInt32);
        cmd.drawIndexed(sm.indexCount, item.instanceCount,
                        static_cast<std::size_t>(sm.firstIndex) * sizeof(std::uint32_t),
                        sm.baseVertex, item.firstInstance);
    }
}

void ShadowRenderer::renderDirectionalCascades(
    rhi::ICommandList& cmd, const std::array<CascadeSlice, kCascadeCount>& cascades,
    const rhi::IBuffer* instanceSsbo, const DefaultMaterialResources& defaultMats,
    const std::vector<ShadowDrawItem>& shadowCasters)
{
    for (std::size_t c = 0; c < kCascadeCount; ++c) {
        rhi::RenderPassClearDesc pass;
        pass.framebuffer = m_csmLayerFbos[c].get();
        pass.width = m_config.csmResolution;
        pass.height = m_config.csmResolution;
        pass.colorLoadOp = rhi::LoadOp::DontCare;
        pass.depthLoadOp = rhi::LoadOp::Clear;
        pass.clearDepth = 1.0f;
        cmd.beginRenderPass(pass);
        executeShadowDraws(cmd, cascades[c].viewProj, instanceSsbo, defaultMats, shadowCasters);
        cmd.endRenderPass();
    }
}

void ShadowRenderer::renderLocalShadowAtlas(rhi::ICommandList& cmd,
                                            const std::vector<GpuPointSpotLight>& lights,
                                            const std::vector<std::uint32_t>& shadowedIndices,
                                            const rhi::IBuffer* instanceSsbo,
                                            const DefaultMaterialResources& defaultMats,
                                            const std::vector<ShadowDrawItem>& shadowCasters)
{
    rhi::RenderPassClearDesc clearPass;
    clearPass.framebuffer = m_atlasFbo.get();
    clearPass.width = m_config.atlasResolution;
    clearPass.height = m_config.atlasResolution;
    clearPass.colorLoadOp = rhi::LoadOp::DontCare;
    clearPass.depthLoadOp = rhi::LoadOp::Clear;
    clearPass.clearDepth = 1.0f;
    cmd.beginRenderPass(clearPass);

    if (!shadowedIndices.empty() && !shadowCasters.empty()) {
        const glm::mat4 invBias = glm::inverse(makeBiasUvMatrix());
        const auto atlasF = static_cast<float>(m_config.atlasResolution);
        for (const std::uint32_t lightIdx : shadowedIndices) {
            if (lightIdx >= lights.size()) {
                continue;
            }
            const GpuPointSpotLight& l = lights[lightIdx];
            const float vpX = l.shadowAtlasRect.x * atlasF;
            const float vpY = l.shadowAtlasRect.y * atlasF;
            const float vpW = l.shadowAtlasRect.z * atlasF;
            const float vpH = l.shadowAtlasRect.w * atlasF;
            cmd.setViewport(rhi::Viewport{vpX, vpY, vpW, vpH, 0.0f, 1.0f});
            const glm::mat4 clipVp = invBias * l.shadowViewProj;
            executeShadowDraws(cmd, clipVp, instanceSsbo, defaultMats, shadowCasters);
        }
    }

    cmd.endRenderPass();
}

} // namespace ge::render
