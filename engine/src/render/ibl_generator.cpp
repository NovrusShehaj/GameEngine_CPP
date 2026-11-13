// engine/src/render/ibl_generator.cpp
// M3-07 GPU compute Image-Based Lighting (IBL) precomputation:
//  - Procedural sky/ground/sun cubemap & equirectangular HDR->cubemap
//  - Diffuse irradiance convolution cubemap
//  - GGX importance-sampled specular prefilter mip chain
//  - 2D Split-Sum BRDF integration LUT
#include "render/ibl_generator.h"

#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace ge::render
{

namespace
{

const char* kCubeFaceHelperGlsl = R"(
vec3 cubeUvToDir(uint face, vec2 uv) {
    // uv in [-1, 1]
    switch (face) {
        case 0u: return normalize(vec3( 1.0, -uv.y, -uv.x)); // +X
        case 1u: return normalize(vec3(-1.0, -uv.y,  uv.x)); // -X
        case 2u: return normalize(vec3( uv.x,  1.0,  uv.y)); // +Y
        case 3u: return normalize(vec3( uv.x, -1.0, -uv.y)); // -Y
        case 4u: return normalize(vec3( uv.x, -uv.y,  1.0)); // +Z
        default: return normalize(vec3(-uv.x, -uv.y, -1.0)); // -Z
    }
}
)";

std::string buildProcSkyComp()
{
    return std::string("#version 460 core\n"
                       "layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;\n"
                       "layout(rgba16f, binding = 0) writeonly uniform imageCube uOutCube;\n"
                       "uniform vec3 uSunToLight;\n"
                       "uniform vec3 uZenithColor;\n"
                       "uniform vec3 uHorizonColor;\n"
                       "uniform vec3 uGroundColor;\n") +
           kCubeFaceHelperGlsl + R"(
void main() {
    ivec2 size = imageSize(uOutCube);
    uvec3 gid = gl_GlobalInvocationID;
    if (gid.x >= uint(size.x) || gid.y >= uint(size.y) || gid.z >= 6u) {
        return;
    }
    vec2 uv = (vec2(gid.xy) + 0.5) / vec2(size) * 2.0 - 1.0;
    vec3 dir = cubeUvToDir(gid.z, uv);

    vec3 col;
    if (dir.y >= 0.0) {
        float t = pow(clamp(dir.y, 0.0, 1.0), 0.55);
        col = mix(uHorizonColor, uZenithColor, t);
        float sunDot = max(dot(dir, normalize(uSunToLight)), 0.0);
        col += vec3(1.0, 0.94, 0.82) * (pow(sunDot, 256.0) * 6.0 + pow(sunDot, 12.0) * 0.25);
    } else {
        float g = clamp(-dir.y * 3.0, 0.0, 1.0);
        col = mix(uHorizonColor * 0.55, uGroundColor, g);
    }
    imageStore(uOutCube, ivec3(gid), vec4(col, 1.0));
}
)";
}

std::string buildEquirectToCubeComp()
{
    return std::string("#version 460 core\n"
                       "layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;\n"
                       "layout(binding = 0) uniform sampler2D uEquirect;\n"
                       "layout(rgba16f, binding = 0) writeonly uniform imageCube uOutCube;\n") +
           kCubeFaceHelperGlsl + R"(
void main() {
    ivec2 size = imageSize(uOutCube);
    uvec3 gid = gl_GlobalInvocationID;
    if (gid.x >= uint(size.x) || gid.y >= uint(size.y) || gid.z >= 6u) {
        return;
    }
    vec2 uv = (vec2(gid.xy) + 0.5) / vec2(size) * 2.0 - 1.0;
    vec3 v = cubeUvToDir(gid.z, uv);
    vec2 eqUv = vec2(atan(v.z, v.x) * 0.15915494, asin(clamp(v.y, -1.0, 1.0)) * 0.31830988) + 0.5;
    vec3 c = min(texture(uEquirect, eqUv).rgb, vec3(64.0));
    imageStore(uOutCube, ivec3(gid), vec4(c, 1.0));
}
)";
}

std::string buildIrradianceComp()
{
    return std::string("#version 460 core\n"
                       "layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;\n"
                       "layout(binding = 0) uniform samplerCube uEnvMap;\n"
                       "layout(rgba16f, binding = 0) writeonly uniform imageCube uIrradianceOut;\n"
                       "const float PI = 3.14159265359;\n") +
           kCubeFaceHelperGlsl + R"(
void main() {
    ivec2 size = imageSize(uIrradianceOut);
    uvec3 gid = gl_GlobalInvocationID;
    if (gid.x >= uint(size.x) || gid.y >= uint(size.y) || gid.z >= 6u) {
        return;
    }
    vec2 uv = (vec2(gid.xy) + 0.5) / vec2(size) * 2.0 - 1.0;
    vec3 N = cubeUvToDir(gid.z, uv);
    vec3 up = abs(N.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 right = normalize(cross(up, N));
    up = normalize(cross(N, right));

    vec3 irradiance = vec3(0.0);
    float sampleCount = 0.0;
    const float delta = 0.09817477; // PI / 32
    for (float phi = 0.0; phi < 2.0 * PI; phi += delta) {
        for (float theta = 0.0; theta < 0.5 * PI; theta += delta) {
            vec3 tangentSample = vec3(sin(theta) * cos(phi), sin(theta) * sin(phi), cos(theta));
            vec3 sampleVec = tangentSample.x * right + tangentSample.y * up + tangentSample.z * N;
            irradiance += min(textureLod(uEnvMap, sampleVec, 1.0).rgb, vec3(32.0)) *
                          cos(theta) * sin(theta);
            sampleCount += 1.0;
        }
    }
    irradiance = PI * irradiance / max(sampleCount, 1.0);
    imageStore(uIrradianceOut, ivec3(gid), vec4(irradiance, 1.0));
}
)";
}

std::string buildPrefilterComp()
{
    return std::string("#version 460 core\n"
                       "layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;\n"
                       "layout(binding = 0) uniform samplerCube uEnvMap;\n"
                       "layout(rgba16f, binding = 0) writeonly uniform imageCube uPrefilterOut;\n"
                       "uniform float uRoughness;\n"
                       "const float PI = 3.14159265359;\n") +
           kCubeFaceHelperGlsl + R"(
float radicalInverseVdC(uint bits) {
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return float(bits) * 2.3283064365386963e-10;
}

vec2 hammersley(uint i, uint N) {
    return vec2(float(i) / float(N), radicalInverseVdC(i));
}

vec3 importanceSampleGGX(vec2 Xi, vec3 N, float roughness) {
    float a = roughness * roughness;
    float phi = 2.0 * PI * Xi.x;
    float cosTheta = sqrt((1.0 - Xi.y) / max(1e-6, 1.0 + (a * a - 1.0) * Xi.y));
    float sinTheta = sqrt(max(0.0, 1.0 - cosTheta * cosTheta));
    vec3 H = vec3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);
    vec3 up = abs(N.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
    vec3 tangent = normalize(cross(up, N));
    vec3 bitangent = cross(N, tangent);
    return normalize(tangent * H.x + bitangent * H.y + N * H.z);
}

void main() {
    ivec2 size = imageSize(uPrefilterOut);
    uvec3 gid = gl_GlobalInvocationID;
    if (gid.x >= uint(size.x) || gid.y >= uint(size.y) || gid.z >= 6u) {
        return;
    }
    vec2 uv = (vec2(gid.xy) + 0.5) / vec2(size) * 2.0 - 1.0;
    vec3 N = cubeUvToDir(gid.z, uv);
    vec3 R = N;
    vec3 V = R;

    const uint SAMPLE_COUNT = 64u;
    vec3 prefiltered = vec3(0.0);
    float totalWeight = 0.0;
    for (uint i = 0u; i < SAMPLE_COUNT; ++i) {
        vec2 Xi = hammersley(i, SAMPLE_COUNT);
        vec3 H = importanceSampleGGX(Xi, N, max(uRoughness, 0.04));
        vec3 L = normalize(2.0 * dot(V, H) * H - V);
        float NdotL = max(dot(N, L), 0.0);
        if (NdotL > 0.0) {
            prefiltered += min(textureLod(uEnvMap, L, uRoughness * 3.0).rgb, vec3(32.0)) * NdotL;
            totalWeight += NdotL;
        }
    }
    prefiltered /= max(totalWeight, 1e-4);
    imageStore(uPrefilterOut, ivec3(gid), vec4(prefiltered, 1.0));
}
)";
}

const char* kBrdfLutCompGlsl = R"(#version 460 core
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
layout(rg16f, binding = 0) writeonly uniform image2D uBrdfLutOut;

const float PI = 3.14159265359;

float radicalInverseVdC(uint bits) {
    bits = (bits << 16u) | (bits >> 16u);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return float(bits) * 2.3283064365386963e-10;
}

vec2 hammersley(uint i, uint N) {
    return vec2(float(i) / float(N), radicalInverseVdC(i));
}

vec3 importanceSampleGGX(vec2 Xi, float roughness) {
    float a = roughness * roughness;
    float phi = 2.0 * PI * Xi.x;
    float cosTheta = sqrt((1.0 - Xi.y) / max(1e-6, 1.0 + (a * a - 1.0) * Xi.y));
    float sinTheta = sqrt(max(0.0, 1.0 - cosTheta * cosTheta));
    return vec3(cos(phi) * sinTheta, sin(phi) * sinTheta, cosTheta);
}

float geometrySchlickGGX(float NdotV, float roughness) {
    float k = (roughness * roughness) * 0.5;
    return NdotV / max(NdotV * (1.0 - k) + k, 1e-5);
}

float geometrySmith(float NdotV, float NdotL, float roughness) {
    return geometrySchlickGGX(NdotV, roughness) * geometrySchlickGGX(NdotL, roughness);
}

void main() {
    ivec2 size = imageSize(uBrdfLutOut);
    uvec2 gid = gl_GlobalInvocationID.xy;
    if (gid.x >= uint(size.x) || gid.y >= uint(size.y)) {
        return;
    }

    float NdotV = max((float(gid.x) + 0.5) / float(size.x), 1e-3);
    float roughness = max((float(gid.y) + 0.5) / float(size.y), 0.02);

    vec3 V = vec3(sqrt(max(0.0, 1.0 - NdotV * NdotV)), 0.0, NdotV);
    float A = 0.0;
    float B = 0.0;
    const uint SAMPLE_COUNT = 64u;
    for (uint i = 0u; i < SAMPLE_COUNT; ++i) {
        vec2 Xi = hammersley(i, SAMPLE_COUNT);
        vec3 H = importanceSampleGGX(Xi, roughness);
        vec3 L = normalize(2.0 * dot(V, H) * H - V);
        float NdotL = max(L.z, 0.0);
        float NdotH = max(H.z, 0.0);
        float VdotH = max(dot(V, H), 0.0);
        if (NdotL > 0.0) {
            float G = geometrySmith(NdotV, NdotL, roughness);
            float G_Vis = (G * VdotH) / max(NdotH * NdotV, 1e-5);
            float Fc = pow(1.0 - VdotH, 5.0);
            A += (1.0 - Fc) * G_Vis;
            B += Fc * G_Vis;
        }
    }
    A /= float(SAMPLE_COUNT);
    B /= float(SAMPLE_COUNT);
    imageStore(uBrdfLutOut, ivec2(gid), vec4(A, B, 0.0, 1.0));
}
)";

} // namespace

IblGenerator::IblGenerator(rhi::IDevice& device, ShaderSystem& shaders) : m_device(device)
{
    m_procSkyComp = shaders.compileComputeFromSource("IBL:ProceduralSky", buildProcSkyComp());
    m_equirectComp =
        shaders.compileComputeFromSource("IBL:EquirectToCube", buildEquirectToCubeComp());
    m_irradianceComp = shaders.compileComputeFromSource("IBL:Irradiance", buildIrradianceComp());
    m_prefilterComp = shaders.compileComputeFromSource("IBL:PrefilterGGX", buildPrefilterComp());
    m_brdfLutComp = shaders.compileComputeFromSource("IBL:BrdfLut", kBrdfLutCompGlsl);

    m_procSkyPipe = m_device.createComputePipeline({m_procSkyComp->sharedProgram(), "Pipe:IBLSky"});
    m_equirectPipe =
        m_device.createComputePipeline({m_equirectComp->sharedProgram(), "Pipe:IBLEquirect"});
    m_irradiancePipe =
        m_device.createComputePipeline({m_irradianceComp->sharedProgram(), "Pipe:IBLIrradiance"});
    m_prefilterPipe =
        m_device.createComputePipeline({m_prefilterComp->sharedProgram(), "Pipe:IBLPrefilter"});
    m_brdfLutPipe =
        m_device.createComputePipeline({m_brdfLutComp->sharedProgram(), "Pipe:IBLBrdfLut"});

    rhi::SamplerDesc cubeSamp;
    cubeSamp.minFilter = rhi::FilterMode::Linear;
    cubeSamp.magFilter = rhi::FilterMode::Linear;
    cubeSamp.mipFilter = rhi::FilterMode::Linear;
    cubeSamp.useMipmaps = true;
    cubeSamp.wrapU = rhi::WrapMode::ClampToEdge;
    cubeSamp.wrapV = rhi::WrapMode::ClampToEdge;
    cubeSamp.wrapW = rhi::WrapMode::ClampToEdge;
    cubeSamp.debugName = "IBL:CubeSampler";
    m_cubemapSampler = m_device.createSampler(cubeSamp);

    rhi::SamplerDesc lutSamp = cubeSamp;
    lutSamp.useMipmaps = false;
    lutSamp.debugName = "IBL:BrdfLutSampler";
    m_lutSampler = m_device.createSampler(lutSamp);
}

IblEnvironment IblGenerator::generateProceduralSky(const glm::vec3& sunDirection,
                                                   const glm::vec3& skyZenith,
                                                   const glm::vec3& skyHorizon,
                                                   const glm::vec3& groundAlbedo)
{
    constexpr std::uint32_t kEnvSize = 128;
    rhi::TextureDesc envDesc;
    envDesc.dimension = rhi::TextureDimension::TexCube;
    envDesc.format = rhi::TextureFormat::RGBA16F;
    envDesc.width = kEnvSize;
    envDesc.height = kEnvSize;
    envDesc.arrayLayers = 6;
    envDesc.mipLevels = 5;
    envDesc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::Storage;
    envDesc.debugName = "IBL:EnvCubemap";
    auto envCube = m_device.createTexture(envDesc);

    rhi::ICommandList& cmd = m_device.immediateCommandList();
    const rhi::ScopedDebugGroup grp(cmd, "IBL:GenerateProceduralSky");
    cmd.bindPipeline(m_procSkyPipe.get());
    cmd.bindImageTexture(0, envCube.get(), 0, true, 0, rhi::ImageAccess::WriteOnly,
                         rhi::TextureFormat::RGBA16F);
    cmd.setUniformVec3(m_procSkyComp->uniformLocation("uSunToLight"),
                       -glm::normalize(sunDirection));
    cmd.setUniformVec3(m_procSkyComp->uniformLocation("uZenithColor"), skyZenith);
    cmd.setUniformVec3(m_procSkyComp->uniformLocation("uHorizonColor"), skyHorizon);
    cmd.setUniformVec3(m_procSkyComp->uniformLocation("uGroundColor"), groundAlbedo);
    cmd.dispatchCompute(kEnvSize / 8u, kEnvSize / 8u, 6u);
    cmd.memoryBarrier(rhi::MemoryBarrierFlags::ShaderImageAccess |
                      rhi::MemoryBarrierFlags::TextureFetch);
    envCube->generateMipmaps();

    return precomputeFromEnvCubemap(std::move(envCube));
}

IblEnvironment IblGenerator::generateFromHdrFile(const std::filesystem::path& hdrFilePath)
{
    int w = 0;
    int h = 0;
    int comp = 0;
    float* pixels = stbi_loadf(hdrFilePath.string().c_str(), &w, &h, &comp, 4);
    if (pixels == nullptr || w <= 0 || h <= 0) {
        if (pixels != nullptr) {
            stbi_image_free(pixels);
        }
        throw std::runtime_error("IblGenerator: failed to load HDR file: " + hdrFilePath.string());
    }

    rhi::TextureDesc eqDesc;
    eqDesc.dimension = rhi::TextureDimension::Tex2D;
    eqDesc.format = rhi::TextureFormat::RGBA32F;
    eqDesc.width = static_cast<std::uint32_t>(w);
    eqDesc.height = static_cast<std::uint32_t>(h);
    eqDesc.mipLevels = 1;
    eqDesc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
    eqDesc.debugName = "IBL:EquirectSource";
    auto eqTex = m_device.createTexture(eqDesc, pixels,
                                        static_cast<std::size_t>(w) * static_cast<std::size_t>(h) *
                                            4u * sizeof(float));
    stbi_image_free(pixels);

    constexpr std::uint32_t kEnvSize = 256;
    rhi::TextureDesc envDesc;
    envDesc.dimension = rhi::TextureDimension::TexCube;
    envDesc.format = rhi::TextureFormat::RGBA16F;
    envDesc.width = kEnvSize;
    envDesc.height = kEnvSize;
    envDesc.arrayLayers = 6;
    envDesc.mipLevels = 6;
    envDesc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::Storage;
    envDesc.debugName = "IBL:EnvCubemapHDR";
    auto envCube = m_device.createTexture(envDesc);

    rhi::ICommandList& cmd = m_device.immediateCommandList();
    const rhi::ScopedDebugGroup grp(cmd, "IBL:EquirectToCubemap");
    cmd.bindPipeline(m_equirectPipe.get());
    cmd.bindTexture(0, eqTex.get(), m_lutSampler.get());
    cmd.bindImageTexture(0, envCube.get(), 0, true, 0, rhi::ImageAccess::WriteOnly,
                         rhi::TextureFormat::RGBA16F);
    cmd.dispatchCompute(kEnvSize / 8u, kEnvSize / 8u, 6u);
    cmd.memoryBarrier(rhi::MemoryBarrierFlags::ShaderImageAccess |
                      rhi::MemoryBarrierFlags::TextureFetch);
    envCube->generateMipmaps();

    return precomputeFromEnvCubemap(std::move(envCube));
}

IblEnvironment IblGenerator::precomputeFromEnvCubemap(std::shared_ptr<rhi::ITexture> envCubemap)
{
    IblEnvironment out;
    out.envCubemap = std::move(envCubemap);
    out.cubemapSampler = m_cubemapSampler;
    out.brdfLutSampler = m_lutSampler;

    rhi::ICommandList& cmd = m_device.immediateCommandList();

    // 1. Irradiance cubemap (32x32x6)
    constexpr std::uint32_t kIrrSize = 32;
    rhi::TextureDesc irrDesc;
    irrDesc.dimension = rhi::TextureDimension::TexCube;
    irrDesc.format = rhi::TextureFormat::RGBA16F;
    irrDesc.width = kIrrSize;
    irrDesc.height = kIrrSize;
    irrDesc.arrayLayers = 6;
    irrDesc.mipLevels = 1;
    irrDesc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::Storage;
    irrDesc.debugName = "IBL:IrradianceCubemap";
    out.irradianceCubemap = m_device.createTexture(irrDesc);

    {
        const rhi::ScopedDebugGroup grp(cmd, "IBL:ConvolveIrradiance");
        cmd.bindPipeline(m_irradiancePipe.get());
        cmd.bindTexture(0, out.envCubemap.get(), m_cubemapSampler.get());
        cmd.bindImageTexture(0, out.irradianceCubemap.get(), 0, true, 0,
                             rhi::ImageAccess::WriteOnly, rhi::TextureFormat::RGBA16F);
        cmd.dispatchCompute(kIrrSize / 8u, kIrrSize / 8u, 6u);
    }

    // 2. Prefiltered specular cubemap (128x128x6, 5 mips)
    constexpr std::uint32_t kPrefSize = 128;
    constexpr std::uint32_t kPrefMips = 5;
    out.prefilteredMipCount = kPrefMips;
    rhi::TextureDesc prefDesc;
    prefDesc.dimension = rhi::TextureDimension::TexCube;
    prefDesc.format = rhi::TextureFormat::RGBA16F;
    prefDesc.width = kPrefSize;
    prefDesc.height = kPrefSize;
    prefDesc.arrayLayers = 6;
    prefDesc.mipLevels = kPrefMips;
    prefDesc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::Storage;
    prefDesc.debugName = "IBL:PrefilteredSpecularCubemap";
    out.prefilteredCubemap = m_device.createTexture(prefDesc);

    {
        const rhi::ScopedDebugGroup grp(cmd, "IBL:PrefilterSpecular");
        cmd.bindPipeline(m_prefilterPipe.get());
        cmd.bindTexture(0, out.envCubemap.get(), m_cubemapSampler.get());
        const std::int32_t locRough = m_prefilterComp->uniformLocation("uRoughness");
        for (std::uint32_t mip = 0; mip < kPrefMips; ++mip) {
            const std::uint32_t mipDim = std::max(1u, kPrefSize >> mip);
            const float roughness = static_cast<float>(mip) / static_cast<float>(kPrefMips - 1u);
            cmd.setUniformFloat(locRough, roughness);
            cmd.bindImageTexture(0, out.prefilteredCubemap.get(), mip, true, 0,
                                 rhi::ImageAccess::WriteOnly, rhi::TextureFormat::RGBA16F);
            cmd.dispatchCompute((mipDim + 7u) / 8u, (mipDim + 7u) / 8u, 6u);
        }
    }

    // 3. 2D Split-Sum BRDF LUT (cached across environments)
    if (!m_cachedBrdfLut) {
        constexpr std::uint32_t kLutSize = 256;
        rhi::TextureDesc lutDesc;
        lutDesc.dimension = rhi::TextureDimension::Tex2D;
        lutDesc.format = rhi::TextureFormat::RG16F;
        lutDesc.width = kLutSize;
        lutDesc.height = kLutSize;
        lutDesc.mipLevels = 1;
        lutDesc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::Storage;
        lutDesc.debugName = "IBL:BrdfLut2D";
        m_cachedBrdfLut = m_device.createTexture(lutDesc);

        const rhi::ScopedDebugGroup grp(cmd, "IBL:IntegrateBrdfLut");
        cmd.bindPipeline(m_brdfLutPipe.get());
        cmd.bindImageTexture(0, m_cachedBrdfLut.get(), 0, false, 0, rhi::ImageAccess::WriteOnly,
                             rhi::TextureFormat::RG16F);
        cmd.dispatchCompute(kLutSize / 8u, kLutSize / 8u, 1u);
    }
    out.brdfLut = m_cachedBrdfLut;

    cmd.memoryBarrier(rhi::MemoryBarrierFlags::ShaderImageAccess |
                      rhi::MemoryBarrierFlags::TextureFetch);
    return out;
}

} // namespace ge::render
