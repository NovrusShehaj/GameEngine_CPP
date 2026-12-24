// engine/src/render/post_processor.cpp
// M3-07 HDR Post-Processing implementation (SSAO, Karis Bloom, ToneMap, SMAA, TAA).
#include "render/post_processor.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace ge::render
{

namespace
{

const char* kFullscreenVertGlsl = R"(#version 460 core
out vec2 vUV;
void main() {
    vec2 pos = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    vUV = pos;
    gl_Position = vec4(pos * 2.0 - 1.0, 0.0, 1.0);
}
)";

const char* kSsaoFragGlsl = R"(#version 460 core
layout(binding = 0) uniform sampler2D uDepthTex;
layout(binding = 1) uniform sampler2D uNoiseTex;

layout(std140, binding = 2) uniform SsaoKernelBlock {
    vec4 uSamples[32];
};

uniform mat4 uProj;
uniform mat4 uInvProj;
uniform vec4 uParams; // x=radius, y=bias, z=intensity, w=0
uniform vec2 uNoiseScale;

in vec2 vUV;
out float FragAO;

vec3 reconstructViewPos(vec2 uv, float depth) {
    vec4 clip = vec4(uv * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
    vec4 view = uInvProj * clip;
    return view.xyz / max(abs(view.w), 1e-6);
}

void main() {
    float centerDepth = texture(uDepthTex, vUV).r;
    if (centerDepth >= 0.99995) {
        FragAO = 1.0;
        return;
    }

    vec3 fragPos = reconstructViewPos(vUV, centerDepth);
    vec2 texel = 1.0 / vec2(textureSize(uDepthTex, 0));
    vec3 posR = reconstructViewPos(vUV + vec2(texel.x, 0.0), texture(uDepthTex, vUV + vec2(texel.x, 0.0)).r);
    vec3 posU = reconstructViewPos(vUV + vec2(0.0, texel.y), texture(uDepthTex, vUV + vec2(0.0, texel.y)).r);
    vec3 normal = normalize(cross(posR - fragPos, posU - fragPos));

    vec3 randomVec = normalize(texture(uNoiseTex, vUV * uNoiseScale).xyz * 2.0 - 1.0);
    vec3 tangent = normalize(randomVec - normal * dot(randomVec, normal));
    vec3 bitangent = cross(normal, tangent);
    mat3 TBN = mat3(tangent, bitangent, normal);

    float radius = uParams.x;
    float bias = uParams.y;
    float occlusion = 0.0;

    for (int i = 0; i < 24; ++i) {
        vec3 sampleView = fragPos + (TBN * uSamples[i].xyz) * radius;
        vec4 offsetClip = uProj * vec4(sampleView, 1.0);
        vec2 sampleUv = (offsetClip.xy / max(abs(offsetClip.w), 1e-6)) * 0.5 + 0.5;
        if (sampleUv.x < 0.0 || sampleUv.x > 1.0 || sampleUv.y < 0.0 || sampleUv.y > 1.0) {
            continue;
        }
        float d = texture(uDepthTex, sampleUv).r;
        if (d >= 0.99995) {
            continue;
        }
        float sampleDepthViewZ = reconstructViewPos(sampleUv, d).z;
        float rangeCheck = smoothstep(0.0, 1.0, radius / max(abs(fragPos.z - sampleDepthViewZ), 1e-4));
        occlusion += (sampleDepthViewZ >= sampleView.z + bias ? 1.0 : 0.0) * rangeCheck;
    }

    float ao = 1.0 - (occlusion / 24.0);
    FragAO = pow(clamp(ao, 0.0, 1.0), max(0.1, uParams.z));
}
)";

const char* kSsaoBlurFragGlsl = R"(#version 460 core
layout(binding = 0) uniform sampler2D uRawAoTex;
layout(binding = 1) uniform sampler2D uDepthTex;

in vec2 vUV;
out float FragAO;

void main() {
    vec2 texel = 1.0 / vec2(textureSize(uRawAoTex, 0));
    float centerDepth = texture(uDepthTex, vUV).r;
    float sum = 0.0;
    float weightSum = 0.0;
    for (int y = -2; y <= 2; ++y) {
        for (int x = -2; x <= 2; ++x) {
            vec2 uv = vUV + vec2(float(x), float(y)) * texel;
            float ao = texture(uRawAoTex, uv).r;
            float d = texture(uDepthTex, uv).r;
            float w = exp(-abs(d - centerDepth) * 400.0);
            sum += ao * w;
            weightSum += w;
        }
    }
    FragAO = sum / max(weightSum, 1e-5);
}
)";

const char* kBloomDownsampleFragGlsl = R"(#version 460 core
layout(binding = 0) uniform sampler2D uSrcTex;

uniform vec4 uThresholdParams; // x=threshold, y=knee, z=isFirstMip(1/0), w=0

in vec2 vUV;
out vec4 FragColor;

float luminance(vec3 c) {
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

vec3 softThreshold(vec3 color, float threshold, float knee) {
    float br = max(max(color.r, color.g), color.b);
    float soft = clamp(br - threshold + knee, 0.0, 2.0 * knee);
    soft = (soft * soft) / max(4.0 * knee, 1e-4);
    float contrib = max(soft, br - threshold) / max(br, 1e-5);
    return color * max(contrib, 0.0);
}

void main() {
    vec2 texel = 1.0 / vec2(textureSize(uSrcTex, 0));
    // 13-tap Jiménez downsample with Karis firefly suppression on mip 0
    vec3 a = texture(uSrcTex, vUV + texel * vec2(-2.0,  2.0)).rgb;
    vec3 b = texture(uSrcTex, vUV + texel * vec2( 0.0,  2.0)).rgb;
    vec3 c = texture(uSrcTex, vUV + texel * vec2( 2.0,  2.0)).rgb;
    vec3 d = texture(uSrcTex, vUV + texel * vec2(-2.0,  0.0)).rgb;
    vec3 e = texture(uSrcTex, vUV).rgb;
    vec3 f = texture(uSrcTex, vUV + texel * vec2( 2.0,  0.0)).rgb;
    vec3 g = texture(uSrcTex, vUV + texel * vec2(-2.0, -2.0)).rgb;
    vec3 h = texture(uSrcTex, vUV + texel * vec2( 0.0, -2.0)).rgb;
    vec3 i = texture(uSrcTex, vUV + texel * vec2( 2.0, -2.0)).rgb;
    vec3 j = texture(uSrcTex, vUV + texel * vec2(-1.0,  1.0)).rgb;
    vec3 k = texture(uSrcTex, vUV + texel * vec2( 1.0,  1.0)).rgb;
    vec3 l = texture(uSrcTex, vUV + texel * vec2(-1.0, -1.0)).rgb;
    vec3 m = texture(uSrcTex, vUV + texel * vec2( 1.0, -1.0)).rgb;

    vec3 outCol;
    if (uThresholdParams.z > 0.5) {
        vec3 g0 = (a + b + d + e) * 0.25;
        vec3 g1 = (b + c + e + f) * 0.25;
        vec3 g2 = (d + e + g + h) * 0.25;
        vec3 g3 = (e + f + h + i) * 0.25;
        vec3 g4 = (j + k + l + m) * 0.25;
        float w0 = 0.125 / (1.0 + luminance(g0));
        float w1 = 0.125 / (1.0 + luminance(g1));
        float w2 = 0.125 / (1.0 + luminance(g2));
        float w3 = 0.125 / (1.0 + luminance(g3));
        float w4 = 0.500 / (1.0 + luminance(g4));
        outCol = (g0 * w0 + g1 * w1 + g2 * w2 + g3 * w3 + g4 * w4) / max(w0 + w1 + w2 + w3 + w4, 1e-5);
        outCol = softThreshold(outCol, uThresholdParams.x, uThresholdParams.y);
    } else {
        outCol = e * 0.125 + (a + c + g + i) * 0.03125 + (b + d + f + h) * 0.0625 +
                 (j + k + l + m) * 0.125;
    }
    FragColor = vec4(max(outCol, vec3(0.0)), 1.0);
}
)";

const char* kBloomUpsampleFragGlsl = R"(#version 460 core
layout(binding = 0) uniform sampler2D uLowMipTex;
layout(binding = 1) uniform sampler2D uHighMipTex;

in vec2 vUV;
out vec4 FragColor;

void main() {
    vec2 d = 1.0 / vec2(textureSize(uLowMipTex, 0));
    vec3 tent =
        texture(uLowMipTex, vUV + vec2(-d.x,  d.y)).rgb * 1.0 +
        texture(uLowMipTex, vUV + vec2( 0.0,  d.y)).rgb * 2.0 +
        texture(uLowMipTex, vUV + vec2( d.x,  d.y)).rgb * 1.0 +
        texture(uLowMipTex, vUV + vec2(-d.x,  0.0)).rgb * 2.0 +
        texture(uLowMipTex, vUV).rgb                    * 4.0 +
        texture(uLowMipTex, vUV + vec2( d.x,  0.0)).rgb * 2.0 +
        texture(uLowMipTex, vUV + vec2(-d.x, -d.y)).rgb * 1.0 +
        texture(uLowMipTex, vUV + vec2( 0.0, -d.y)).rgb * 2.0 +
        texture(uLowMipTex, vUV + vec2( d.x, -d.y)).rgb * 1.0;
    tent *= (1.0 / 16.0);
    vec3 base = texture(uHighMipTex, vUV).rgb;
    FragColor = vec4(base + tent * 0.85, 1.0);
}
)";

const char* kToneMapFragGlsl = R"(#version 460 core
layout(binding = 0) uniform sampler2D uHdrColorTex;
layout(binding = 1) uniform sampler2D uBloomTex;

uniform vec4 uToneParams; // x=exposureLinear, y=bloomIntensity, z=operator(0=ACES,1=AgX,2=Reinhard), w=bloomEnable

in vec2 vUV;
out vec4 FragColor;

vec3 acesFilmic(vec3 x) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

vec3 agxApprox(vec3 val) {
    const mat3 agxMat = mat3(
        0.842479062253094,  0.0423282422610123, 0.0423756549057051,
        0.0784335999999992, 0.878468636469772,  0.0784336,
        0.0792237451477643, 0.0791661274605434, 0.879142973793104);
    val = agxMat * max(val, vec3(1e-6));
    val = clamp((log2(val) + 12.47393) / 16.5, 0.0, 1.0);
    val = val * val * (3.0 - 2.0 * val);
    return val;
}

vec3 linearToSrgb(vec3 lin) {
    bvec3 cutoff = lessThan(lin, vec3(0.0031308));
    vec3 higher = vec3(1.055) * pow(max(lin, vec3(0.0)), vec3(1.0 / 2.4)) - vec3(0.055);
    vec3 lower = lin * vec3(12.92);
    return mix(higher, lower, cutoff);
}

void main() {
    vec3 hdr = texture(uHdrColorTex, vUV).rgb;
    if (uToneParams.w > 0.5) {
        hdr += texture(uBloomTex, vUV).rgb * uToneParams.y;
    }
    hdr *= uToneParams.x;

    vec3 mapped;
    int op = int(uToneParams.z + 0.5);
    if (op == 1) {
        mapped = agxApprox(hdr);
    } else if (op == 2) {
        mapped = hdr / (hdr + vec3(1.0));
        mapped = linearToSrgb(mapped);
        FragColor = vec4(mapped, 1.0);
        return;
    } else {
        mapped = acesFilmic(hdr);
    }
    FragColor = vec4(linearToSrgb(mapped), 1.0);
}
)";

// Single-pass morphological edge-directed neighborhood anti-aliasing (SMAA-lite)
const char* kSmaaFragGlsl = R"(#version 460 core
layout(binding = 0) uniform sampler2D uLdrTex;

in vec2 vUV;
out vec4 FragColor;

float luma(vec3 rgb) {
    return dot(rgb, vec3(0.299, 0.587, 0.114));
}

void main() {
    vec2 rcpFrame = 1.0 / vec2(textureSize(uLdrTex, 0));
    vec3 rgbM  = texture(uLdrTex, vUV).rgb;
    vec3 rgbNW = texture(uLdrTex, vUV + vec2(-1.0, -1.0) * rcpFrame).rgb;
    vec3 rgbNE = texture(uLdrTex, vUV + vec2( 1.0, -1.0) * rcpFrame).rgb;
    vec3 rgbSW = texture(uLdrTex, vUV + vec2(-1.0,  1.0) * rcpFrame).rgb;
    vec3 rgbSE = texture(uLdrTex, vUV + vec2( 1.0,  1.0) * rcpFrame).rgb;

    float lumaM  = luma(rgbM);
    float lumaNW = luma(rgbNW);
    float lumaNE = luma(rgbNE);
    float lumaSW = luma(rgbSW);
    float lumaSE = luma(rgbSE);

    float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
    float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));
    float contrast = lumaMax - lumaMin;
    if (contrast < max(0.0312, lumaMax * 0.125)) {
        FragColor = vec4(rgbM, 1.0);
        return;
    }

    vec2 dir;
    dir.x = -((lumaNW + lumaNE) - (lumaSW + lumaSE));
    dir.y =  ((lumaNW + lumaSW) - (lumaNE + lumaSE));

    float dirReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * (0.25 * 0.125), 1.0 / 128.0);
    float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
    dir = clamp(dir * rcpDirMin, vec2(-8.0), vec2(8.0)) * rcpFrame;

    vec3 rgbA = 0.5 * (
        texture(uLdrTex, vUV + dir * (1.0 / 3.0 - 0.5)).rgb +
        texture(uLdrTex, vUV + dir * (2.0 / 3.0 - 0.5)).rgb);
    vec3 rgbB = rgbA * 0.5 + 0.25 * (
        texture(uLdrTex, vUV + dir * -0.5).rgb +
        texture(uLdrTex, vUV + dir *  0.5).rgb);

    float lumaB = luma(rgbB);
    vec3 outCol = (lumaB < lumaMin || lumaB > lumaMax) ? rgbA : rgbB;
    FragColor = vec4(outCol, 1.0);
}
)";

// Temporal Anti-Aliasing with depth-reprojected velocity & YCoCg 3x3 variance clipping
const char* kTaaFragGlsl = R"(#version 460 core
layout(binding = 0) uniform sampler2D uCurrentTex;
layout(binding = 1) uniform sampler2D uHistoryTex;
layout(binding = 2) uniform sampler2D uDepthTex;

uniform mat4 uInvViewProj;
uniform mat4 uPrevViewProj;
uniform vec2 uParams; // x = feedback, y = historyValid (1/0)

in vec2 vUV;
out vec4 FragColor;

vec3 rgbToYCoCg(vec3 c) {
    return vec3(
        0.25 * c.r + 0.5 * c.g + 0.25 * c.b,
        0.5 * c.r - 0.5 * c.b,
        -0.25 * c.r + 0.5 * c.g - 0.25 * c.b);
}

vec3 yCoCgToRgb(vec3 ycc) {
    float tmp = ycc.x - ycc.z;
    return clamp(vec3(tmp + ycc.y, ycc.x + ycc.z, tmp - ycc.y), 0.0, 1.0);
}

void main() {
    vec3 currentRgb = texture(uCurrentTex, vUV).rgb;
    if (uParams.y < 0.5) {
        FragColor = vec4(currentRgb, 1.0);
        return;
    }

    float depth = texture(uDepthTex, vUV).r;
    vec4 clip = vec4(vUV * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
    vec4 worldPos = uInvViewProj * clip;
    worldPos /= max(abs(worldPos.w), 1e-6);

    vec4 prevClip = uPrevViewProj * worldPos;
    vec2 prevUv = (prevClip.xy / max(abs(prevClip.w), 1e-6)) * 0.5 + 0.5;
    if (prevUv.x < 0.0 || prevUv.x > 1.0 || prevUv.y < 0.0 || prevUv.y > 1.0) {
        FragColor = vec4(currentRgb, 1.0);
        return;
    }

    // 3x3 neighborhood YCoCg moments for variance clipping
    vec2 texel = 1.0 / vec2(textureSize(uCurrentTex, 0));
    vec3 m1 = vec3(0.0);
    vec3 m2 = vec3(0.0);
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec3 s = rgbToYCoCg(texture(uCurrentTex, vUV + vec2(x, y) * texel).rgb);
            m1 += s;
            m2 += s * s;
        }
    }
    m1 /= 9.0;
    vec3 sigma = sqrt(max(vec3(0.0), m2 / 9.0 - m1 * m1));
    vec3 boxMin = m1 - 1.25 * sigma;
    vec3 boxMax = m1 + 1.25 * sigma;

    vec3 historyYcc = clamp(rgbToYCoCg(texture(uHistoryTex, prevUv).rgb), boxMin, boxMax);
    vec3 currentYcc = rgbToYCoCg(currentRgb);
    vec3 resolved = yCoCgToRgb(mix(currentYcc, historyYcc, clamp(uParams.x, 0.0, 0.95)));
    FragColor = vec4(resolved, 1.0);
}
)";

float halton(std::uint64_t index, std::uint32_t base) noexcept
{
    float f = 1.0f;
    float r = 0.0f;
    std::uint64_t i = index;
    while (i > 0) {
        f /= static_cast<float>(base);
        r += f * static_cast<float>(i % base);
        i /= base;
    }
    return r;
}

} // namespace

PostProcessor::PostProcessor(rhi::IDevice& device, ShaderSystem& shaders)
    : m_device(device), m_shaders(shaders)
{
    rhi::SamplerDesc lin;
    lin.minFilter = rhi::FilterMode::Linear;
    lin.magFilter = rhi::FilterMode::Linear;
    lin.useMipmaps = false;
    lin.wrapU = rhi::WrapMode::ClampToEdge;
    lin.wrapV = rhi::WrapMode::ClampToEdge;
    lin.debugName = "Post:SamplerLinearClamp";
    m_linearClamp = m_device.createSampler(lin);

    rhi::SamplerDesc nearS = lin;
    nearS.minFilter = rhi::FilterMode::Nearest;
    nearS.magFilter = rhi::FilterMode::Nearest;
    nearS.debugName = "Post:SamplerNearestClamp";
    m_nearestClamp = m_device.createSampler(nearS);

    rhi::SamplerDesc rep = nearS;
    rep.wrapU = rhi::WrapMode::Repeat;
    rep.wrapV = rhi::WrapMode::Repeat;
    rep.debugName = "Post:SamplerNoiseRepeat";
    m_noiseRepeat = m_device.createSampler(rep);

    // Deterministic 32-sample cosine-weighted hemisphere kernel + 4x4 tangent rotation noise
    m_ssaoKernel.resize(32);
    for (std::uint32_t i = 0; i < 32; ++i) {
        const float u1 = halton(i + 1u, 2u) * 2.0f - 1.0f;
        const float u2 = halton(i + 1u, 3u) * 2.0f - 1.0f;
        const float u3 = halton(i + 1u, 5u);
        glm::vec3 s = glm::normalize(glm::vec3(u1, u2, std::max(0.12f, u3)));
        float scale = static_cast<float>(i) / 32.0f;
        scale = 0.1f + 0.9f * scale * scale;
        s *= scale;
        m_ssaoKernel[i] = glm::vec4(s, 0.0f);
    }

    rhi::BufferDesc kernDesc;
    kernDesc.size = m_ssaoKernel.size() * sizeof(glm::vec4);
    kernDesc.usage = rhi::BufferUsage::Uniform;
    kernDesc.memoryAccess = rhi::MemoryAccess::GpuOnly;
    kernDesc.debugName = "UBO:SsaoKernel";
    m_ssaoKernelUbo = m_device.createBuffer(kernDesc, m_ssaoKernel.data());

    std::array<std::uint8_t, 64> noiseBytes{};
    for (std::uint32_t i = 0; i < 16; ++i) {
        const float angle = (static_cast<float>(i) / 16.0f) * 2.0f * std::numbers::pi_v<float>;
        noiseBytes[i * 4u + 0u] =
            static_cast<std::uint8_t>((std::cos(angle) * 0.5f + 0.5f) * 255.0f);
        noiseBytes[i * 4u + 1u] =
            static_cast<std::uint8_t>((std::sin(angle) * 0.5f + 0.5f) * 255.0f);
        noiseBytes[i * 4u + 2u] = 128u;
        noiseBytes[i * 4u + 3u] = 255u;
    }
    rhi::TextureDesc noiseDesc;
    noiseDesc.dimension = rhi::TextureDimension::Tex2D;
    noiseDesc.format = rhi::TextureFormat::RGBA8_UNORM;
    noiseDesc.width = 4;
    noiseDesc.height = 4;
    noiseDesc.mipLevels = 1;
    noiseDesc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
    noiseDesc.debugName = "Post:SsaoNoise4x4";
    m_ssaoNoiseTex = m_device.createTexture(noiseDesc, noiseBytes.data(), noiseBytes.size());

    ensureFullscreenPipeline(m_ssaoShader, m_ssaoPipe, rhi::TextureFormat::R8_UNORM, "Post:SSAO",
                             kSsaoFragGlsl);
    ensureFullscreenPipeline(m_ssaoBlurShader, m_ssaoBlurPipe, rhi::TextureFormat::R8_UNORM,
                             "Post:SSAOBlur", kSsaoBlurFragGlsl);
    ensureFullscreenPipeline(m_bloomDownShader, m_bloomDownPipe, rhi::TextureFormat::RGBA16F,
                             "Post:BloomDownsample", kBloomDownsampleFragGlsl);
    ensureFullscreenPipeline(m_bloomUpShader, m_bloomUpPipe, rhi::TextureFormat::RGBA16F,
                             "Post:BloomUpsample", kBloomUpsampleFragGlsl);
    ensureFullscreenPipeline(m_toneMapShader, m_toneMapPipe, rhi::TextureFormat::RGBA8_UNORM,
                             "Post:ToneMap", kToneMapFragGlsl);
    ensureFullscreenPipeline(m_smaaShader, m_smaaPipe, rhi::TextureFormat::RGBA8_UNORM, "Post:SMAA",
                             kSmaaFragGlsl);
    ensureFullscreenPipeline(m_taaShader, m_taaPipe, rhi::TextureFormat::RGBA8_UNORM, "Post:TAA",
                             kTaaFragGlsl);
}

void PostProcessor::ensureFullscreenPipeline(std::shared_ptr<ShaderVariant>& shader,
                                             std::shared_ptr<rhi::IPipeline>& pipeline,
                                             rhi::TextureFormat /*targetFmt*/,
                                             const std::string& name, const char* fragSrc)
{
    shader = m_shaders.compileGraphicsFromSource(name, kFullscreenVertGlsl, fragSrc);
    rhi::GraphicsPipelineDesc desc;
    desc.shader = shader->sharedProgram();
    desc.topology = rhi::PrimitiveTopology::Triangles;
    desc.raster.cullMode = rhi::CullMode::None;
    desc.depthStencil.depthTestEnable = false;
    desc.depthStencil.depthWriteEnable = false;
    desc.blend.blendEnable = false;
    desc.framebufferSrgb = false;
    desc.debugName = "Pipe:" + name;
    pipeline = m_device.createGraphicsPipeline(desc);
}

glm::vec2 PostProcessor::computeCameraJitterNdc(std::uint64_t frameIndex, std::uint32_t width,
                                                std::uint32_t height,
                                                AntiAliasingMode mode) const noexcept
{
    if (mode != AntiAliasingMode::TAA || width == 0 || height == 0) {
        return glm::vec2(0.0f);
    }
    const std::uint64_t sampleIdx = (frameIndex % 8u) + 1u;
    const float jx = (halton(sampleIdx, 2u) - 0.5f) * 2.0f / static_cast<float>(width);
    const float jy = (halton(sampleIdx, 3u) - 0.5f) * 2.0f / static_cast<float>(height);
    return glm::vec2(jx, jy);
}

void PostProcessor::resetTemporalHistory()
{
    m_taaHistoryValid = false;
}

void PostProcessor::ensureTaaHistory(std::uint32_t width, std::uint32_t height)
{
    if (m_taaHistory[0] && m_taaWidth == width && m_taaHeight == height) {
        return;
    }
    rhi::TextureDesc d;
    d.dimension = rhi::TextureDimension::Tex2D;
    d.format = rhi::TextureFormat::RGBA8_UNORM;
    d.width = width;
    d.height = height;
    d.mipLevels = 1;
    d.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::ColorAttachment |
              rhi::TextureUsage::TransferDst;
    d.debugName = "Post:TaaHistory0";
    m_taaHistory[0] = m_device.createTexture(d);
    d.debugName = "Post:TaaHistory1";
    m_taaHistory[1] = m_device.createTexture(d);
    m_taaWidth = width;
    m_taaHeight = height;
    m_taaHistoryValid = false;
}

FrameGraphResourceHandle
PostProcessor::addSsaoPasses(FrameGraph& graph, FrameGraphResourceHandle resolvedDepth,
                             const glm::mat4& proj, const glm::mat4& invProj, std::uint32_t width,
                             std::uint32_t height, const PostProcessSettings& settings)
{
    const std::uint32_t aoW = std::max(1u, width / 2u);
    const std::uint32_t aoH = std::max(1u, height / 2u);

    rhi::TextureDesc aoDesc;
    aoDesc.dimension = rhi::TextureDimension::Tex2D;
    aoDesc.format = rhi::TextureFormat::R8_UNORM;
    aoDesc.width = aoW;
    aoDesc.height = aoH;
    aoDesc.mipLevels = 1;
    aoDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;

    const FrameGraphResourceHandle rawAo = graph.addPass(
        "SSAO",
        [&](FrameGraphBuilder& b) {
            b.read(resolvedDepth);
            return b.createTexture("SSAO_Raw", aoDesc);
        },
        [this, resolvedDepth, proj, invProj, aoW, aoH, settings](FrameGraphResourceHandle rawAoOut,
                                                                 const FrameGraphResources& res,
                                                                 rhi::ICommandList& cmd) {
            rhi::FramebufferDesc fboDesc;
            fboDesc.colorAttachments = {{res.getSharedTexture(rawAoOut), 0, 0, false}};
            fboDesc.width = aoW;
            fboDesc.height = aoH;
            fboDesc.debugName = "FBO:SSAO_Raw";

            rhi::RenderPassClearDesc rp;
            rp.framebuffer = res.acquireFramebuffer(fboDesc);
            rp.width = aoW;
            rp.height = aoH;
            rp.colorLoadOp = rhi::LoadOp::Clear;
            rp.clearColor = glm::vec4(1.0f);
            rp.depthLoadOp = rhi::LoadOp::DontCare;
            cmd.beginRenderPass(rp);

            if (settings.enableSsao) {
                cmd.bindPipeline(m_ssaoPipe.get());
                cmd.bindTexture(0, res.getTexture(resolvedDepth), m_nearestClamp.get());
                cmd.bindTexture(1, m_ssaoNoiseTex.get(), m_noiseRepeat.get());
                cmd.bindUniformBuffer(2, m_ssaoKernelUbo.get());
                cmd.setUniformMat4(m_ssaoShader->uniformLocation("uProj"), proj);
                cmd.setUniformMat4(m_ssaoShader->uniformLocation("uInvProj"), invProj);
                cmd.setUniformVec4(m_ssaoShader->uniformLocation("uParams"),
                                   glm::vec4(settings.ssaoRadius, settings.ssaoBias,
                                             settings.ssaoIntensity, 0.0f));
                cmd.setUniformVec2(
                    m_ssaoShader->uniformLocation("uNoiseScale"),
                    glm::vec2(static_cast<float>(aoW) * 0.25f, static_cast<float>(aoH) * 0.25f));
                cmd.draw(3);
            }
            cmd.endRenderPass();
        });

    const FrameGraphResourceHandle blurredAo = graph.addPass(
        "SSAOBlur",
        [&](FrameGraphBuilder& b) {
            b.read(rawAo);
            b.read(resolvedDepth);
            return b.createTexture("SSAO_Blurred", aoDesc);
        },
        [this, rawAo, resolvedDepth, aoW, aoH, settings](FrameGraphResourceHandle blurredAoOut,
                                                         const FrameGraphResources& res,
                                                         rhi::ICommandList& cmd) {
            rhi::FramebufferDesc fboDesc;
            fboDesc.colorAttachments = {{res.getSharedTexture(blurredAoOut), 0, 0, false}};
            fboDesc.width = aoW;
            fboDesc.height = aoH;
            fboDesc.debugName = "FBO:SSAO_Blurred";

            rhi::RenderPassClearDesc rp;
            rp.framebuffer = res.acquireFramebuffer(fboDesc);
            rp.width = aoW;
            rp.height = aoH;
            rp.colorLoadOp = rhi::LoadOp::Clear;
            rp.clearColor = glm::vec4(1.0f);
            rp.depthLoadOp = rhi::LoadOp::DontCare;
            cmd.beginRenderPass(rp);

            if (settings.enableSsao) {
                cmd.bindPipeline(m_ssaoBlurPipe.get());
                cmd.bindTexture(0, res.getTexture(rawAo), m_linearClamp.get());
                cmd.bindTexture(1, res.getTexture(resolvedDepth), m_nearestClamp.get());
                cmd.draw(3);
            }
            cmd.endRenderPass();
        });

    return blurredAo;
}

FrameGraphResourceHandle
PostProcessor::addPostPasses(FrameGraph& graph, FrameGraphResourceHandle hdrColor,
                             FrameGraphResourceHandle resolvedDepth, const glm::mat4& invViewProj,
                             const glm::mat4& prevViewProj, std::uint32_t width,
                             std::uint32_t height, const PostProcessSettings& settings)
{
    // 1. Progressive 4-level Bloom chain (when enabled)
    FrameGraphResourceHandle bloomOutput{};
    if (settings.enableBloom && settings.bloomIntensity > 1e-4f) {
        constexpr std::size_t kBloomLevels = 4;
        std::array<FrameGraphResourceHandle, kBloomLevels> downHandles{};
        std::array<std::uint32_t, kBloomLevels> mipW{};
        std::array<std::uint32_t, kBloomLevels> mipH{};

        for (std::size_t i = 0; i < kBloomLevels; ++i) {
            mipW[i] = std::max(2u, width >> (i + 1u));
            mipH[i] = std::max(2u, height >> (i + 1u));
            const FrameGraphResourceHandle src = (i == 0) ? hdrColor : downHandles[i - 1];
            const std::uint32_t w = mipW[i];
            const std::uint32_t h = mipH[i];
            const bool first = (i == 0);

            rhi::TextureDesc bd;
            bd.dimension = rhi::TextureDimension::Tex2D;
            bd.format = rhi::TextureFormat::RGBA16F;
            bd.width = w;
            bd.height = h;
            bd.mipLevels = 1;
            bd.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;

            downHandles[i] = graph.addPass(
                "BloomDown" + std::to_string(i),
                [&](FrameGraphBuilder& b) {
                    b.read(src);
                    return b.createTexture("BloomDown_" + std::to_string(i), bd);
                },
                [this, src, w, h, first, settings](FrameGraphResourceHandle dst,
                                                   const FrameGraphResources& res,
                                                   rhi::ICommandList& cmd) {
                    rhi::FramebufferDesc fboDesc;
                    fboDesc.colorAttachments = {{res.getSharedTexture(dst), 0, 0, false}};
                    fboDesc.width = w;
                    fboDesc.height = h;
                    fboDesc.debugName = "FBO:BloomDown";
                    rhi::RenderPassClearDesc rp;
                    rp.framebuffer = res.acquireFramebuffer(fboDesc);
                    rp.width = w;
                    rp.height = h;
                    rp.colorLoadOp = rhi::LoadOp::DontCare;
                    rp.depthLoadOp = rhi::LoadOp::DontCare;
                    cmd.beginRenderPass(rp);
                    cmd.bindPipeline(m_bloomDownPipe.get());
                    cmd.bindTexture(0, res.getTexture(src), m_linearClamp.get());
                    cmd.setUniformVec4(m_bloomDownShader->uniformLocation("uThresholdParams"),
                                       glm::vec4(settings.bloomThreshold, settings.bloomKnee,
                                                 first ? 1.0f : 0.0f, 0.0f));
                    cmd.draw(3);
                    cmd.endRenderPass();
                });
        }

        FrameGraphResourceHandle curLow = downHandles[kBloomLevels - 1];
        for (int i = static_cast<int>(kBloomLevels) - 2; i >= 0; --i) {
            const auto idx = static_cast<std::size_t>(i);
            const FrameGraphResourceHandle high = downHandles[idx];
            const FrameGraphResourceHandle low = curLow;
            const std::uint32_t w = mipW[idx];
            const std::uint32_t h = mipH[idx];

            rhi::TextureDesc ud;
            ud.dimension = rhi::TextureDimension::Tex2D;
            ud.format = rhi::TextureFormat::RGBA16F;
            ud.width = w;
            ud.height = h;
            ud.mipLevels = 1;
            ud.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled;

            curLow = graph.addPass(
                "BloomUp" + std::to_string(idx),
                [&](FrameGraphBuilder& b) {
                    b.read(low);
                    b.read(high);
                    return b.createTexture("BloomUp_" + std::to_string(idx), ud);
                },
                [this, low, high, w, h](FrameGraphResourceHandle upDst,
                                        const FrameGraphResources& res, rhi::ICommandList& cmd) {
                    rhi::FramebufferDesc fboDesc;
                    fboDesc.colorAttachments = {{res.getSharedTexture(upDst), 0, 0, false}};
                    fboDesc.width = w;
                    fboDesc.height = h;
                    fboDesc.debugName = "FBO:BloomUp";
                    rhi::RenderPassClearDesc rp;
                    rp.framebuffer = res.acquireFramebuffer(fboDesc);
                    rp.width = w;
                    rp.height = h;
                    rp.colorLoadOp = rhi::LoadOp::DontCare;
                    rp.depthLoadOp = rhi::LoadOp::DontCare;
                    cmd.beginRenderPass(rp);
                    cmd.bindPipeline(m_bloomUpPipe.get());
                    cmd.bindTexture(0, res.getTexture(low), m_linearClamp.get());
                    cmd.bindTexture(1, res.getTexture(high), m_linearClamp.get());
                    cmd.draw(3);
                    cmd.endRenderPass();
                });
        }
        bloomOutput = curLow;
    }

    // 2. ToneMapping + Exposure -> LDR RGBA8
    rhi::TextureDesc ldrDesc;
    ldrDesc.dimension = rhi::TextureDimension::Tex2D;
    ldrDesc.format = rhi::TextureFormat::RGBA8_UNORM;
    ldrDesc.width = width;
    ldrDesc.height = height;
    ldrDesc.mipLevels = 1;
    ldrDesc.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled |
                    rhi::TextureUsage::TransferSrc;

    const FrameGraphResourceHandle toneMappedLdr = graph.addPass(
        "ToneMap",
        [&](FrameGraphBuilder& b) {
            b.read(hdrColor);
            if (bloomOutput.valid()) {
                b.read(bloomOutput);
            }
            return b.createTexture("LDR_ToneMapped", ldrDesc);
        },
        [this, hdrColor, bloomOutput, width, height,
         settings](FrameGraphResourceHandle toneMappedOut, const FrameGraphResources& res,
                   rhi::ICommandList& cmd) {
            rhi::FramebufferDesc fboDesc;
            fboDesc.colorAttachments = {{res.getSharedTexture(toneMappedOut), 0, 0, false}};
            fboDesc.width = width;
            fboDesc.height = height;
            fboDesc.debugName = "FBO:ToneMap";
            rhi::RenderPassClearDesc rp;
            rp.framebuffer = res.acquireFramebuffer(fboDesc);
            rp.width = width;
            rp.height = height;
            rp.colorLoadOp = rhi::LoadOp::DontCare;
            rp.depthLoadOp = rhi::LoadOp::DontCare;
            cmd.beginRenderPass(rp);
            cmd.bindPipeline(m_toneMapPipe.get());
            cmd.bindTexture(0, res.getTexture(hdrColor), m_linearClamp.get());
            const rhi::ITexture* bloomTex =
                bloomOutput.valid() ? res.getTexture(bloomOutput) : res.getTexture(hdrColor);
            cmd.bindTexture(1, bloomTex, m_linearClamp.get());
            const float expMul = std::exp2(settings.exposureEv100);
            cmd.setUniformVec4(m_toneMapShader->uniformLocation("uToneParams"),
                               glm::vec4(expMul, settings.bloomIntensity,
                                         static_cast<float>(settings.toneMapper),
                                         bloomOutput.valid() ? 1.0f : 0.0f));
            cmd.draw(3);
            cmd.endRenderPass();
        });

    if (settings.antiAliasing == AntiAliasingMode::None) {
        return toneMappedLdr;
    }

    if (settings.antiAliasing == AntiAliasingMode::SMAA) {
        return graph.addPass(
            "SMAA",
            [&](FrameGraphBuilder& b) {
                b.read(toneMappedLdr);
                return b.createTexture("LDR_SMAA", ldrDesc);
            },
            [this, toneMappedLdr, width, height](FrameGraphResourceHandle smaaOut,
                                                 const FrameGraphResources& res,
                                                 rhi::ICommandList& cmd) {
                rhi::FramebufferDesc fboDesc;
                fboDesc.colorAttachments = {{res.getSharedTexture(smaaOut), 0, 0, false}};
                fboDesc.width = width;
                fboDesc.height = height;
                fboDesc.debugName = "FBO:SMAA";
                rhi::RenderPassClearDesc rp;
                rp.framebuffer = res.acquireFramebuffer(fboDesc);
                rp.width = width;
                rp.height = height;
                rp.colorLoadOp = rhi::LoadOp::DontCare;
                rp.depthLoadOp = rhi::LoadOp::DontCare;
                cmd.beginRenderPass(rp);
                cmd.bindPipeline(m_smaaPipe.get());
                cmd.bindTexture(0, res.getTexture(toneMappedLdr), m_linearClamp.get());
                cmd.draw(3);
                cmd.endRenderPass();
            });
    }

    // Temporal Anti-Aliasing (TAA)
    ensureTaaHistory(width, height);
    const std::uint32_t readIdx = 1u - m_taaWriteIdx;
    const std::uint32_t writeIdx = m_taaWriteIdx;
    const bool histValid = m_taaHistoryValid;
    m_taaWriteIdx = readIdx;
    m_taaHistoryValid = true;

    const FrameGraphResourceHandle prevHistHandle =
        graph.importTexture("TAA_HistoryPrev", m_taaHistory[readIdx]);
    const FrameGraphResourceHandle nextHistHandle =
        graph.importTexture("TAA_HistoryOut", m_taaHistory[writeIdx]);

    graph.addPass(
        "TAA",
        [&](FrameGraphBuilder& b) {
            b.read(toneMappedLdr);
            b.read(prevHistHandle);
            b.read(resolvedDepth);
            b.write(nextHistHandle);
        },
        [this, toneMappedLdr, prevHistHandle, resolvedDepth, nextHistHandle, invViewProj,
         prevViewProj, width, height, histValid,
         settings](const FrameGraphResources& res, rhi::ICommandList& cmd) {
            rhi::FramebufferDesc fboDesc;
            fboDesc.colorAttachments = {{res.getSharedTexture(nextHistHandle), 0, 0, false}};
            fboDesc.width = width;
            fboDesc.height = height;
            fboDesc.debugName = "FBO:TAA";
            rhi::RenderPassClearDesc rp;
            rp.framebuffer = res.acquireFramebuffer(fboDesc);
            rp.width = width;
            rp.height = height;
            rp.colorLoadOp = rhi::LoadOp::DontCare;
            rp.depthLoadOp = rhi::LoadOp::DontCare;
            cmd.beginRenderPass(rp);
            cmd.bindPipeline(m_taaPipe.get());
            cmd.bindTexture(0, res.getTexture(toneMappedLdr), m_linearClamp.get());
            cmd.bindTexture(1, res.getTexture(prevHistHandle), m_linearClamp.get());
            cmd.bindTexture(2, res.getTexture(resolvedDepth), m_nearestClamp.get());
            cmd.setUniformMat4(m_taaShader->uniformLocation("uInvViewProj"), invViewProj);
            cmd.setUniformMat4(m_taaShader->uniformLocation("uPrevViewProj"), prevViewProj);
            cmd.setUniformVec2(m_taaShader->uniformLocation("uParams"),
                               glm::vec2(settings.taaFeedback, histValid ? 1.0f : 0.0f));
            cmd.draw(3);
            cmd.endRenderPass();
        });

    return nextHistHandle;
}

} // namespace ge::render
