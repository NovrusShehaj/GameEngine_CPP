// engine/src/render/environment_renderer.cpp
#include "render/environment_renderer.h"

#include <glm/gtc/matrix_inverse.hpp>

namespace ge::render
{
namespace
{

const char* kSkyVert = R"(#version 460 core
out vec2 vUv;
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    vUv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

const char* kSkyFrag = R"(#version 460 core
layout(std140, binding = 0) uniform SkyUniforms {
    mat4 uInvViewProj;
    vec4 uSunDirectionAndIntensity;
    vec4 uSunColor;
    vec4 uSkyZenith;
    vec4 uSkyHorizon;
    vec4 uGroundColor;
    vec4 uCloudColor;
    vec4 uCloudParams;
    vec4 uCloudWindAndTime;
};

in vec2 vUv;
out vec4 FragColor;

float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float valueNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash21(i), hash21(i + vec2(1, 0)), f.x),
               mix(hash21(i + vec2(0, 1)), hash21(i + vec2(1, 1)), f.x), f.y);
}

float fbm(vec2 p) {
    float sum = 0.0;
    float amp = 0.5;
    for (int i = 0; i < 5; ++i) {
        sum += valueNoise(p) * amp;
        p *= 2.03;
        amp *= 0.5;
    }
    return sum;
}

void main() {
    vec2 ndc = vUv * 2.0 - 1.0;
    vec4 p = uInvViewProj * vec4(ndc, 1.0, 1.0);
    vec3 ray = normalize(p.xyz / p.w);
    vec3 sun = normalize(uSunDirectionAndIntensity.xyz);
    float horizon = smoothstep(-0.08, 0.6, ray.y);
    vec3 sky = mix(uSkyHorizon.rgb, uSkyZenith.rgb, horizon);
    float sundot = max(dot(ray, sun), 0.0);
    sky += uSunColor.rgb * pow(sundot, 900.0) * 18.0;
    sky += uSunColor.rgb * pow(sundot, 24.0) * 0.18;

    // Layered procedural clouds: project the ray onto a horizontal plane,
    // advect it by the weather wind, and threshold an fBm field. The result is
    // a two-layer composite with a cheap silver lining toward the sun.
    float coverage = clamp(uCloudParams.x, 0.0, 1.0);
    float density = clamp(uCloudParams.y, 0.0, 1.0);
    vec3 cloud = uCloudColor.rgb;
    if (coverage > 0.001 && ray.y > 0.015) {
        float altitude = 1400.0;
        float t = altitude / ray.y;
        vec2 p0 = ray.xz * t + uCloudWindAndTime.xy * uCloudWindAndTime.z;
        float base = fbm(p0 * 0.00085);
        float detail = fbm(p0 * 0.0031 + 17.0);
        float field = base * 0.72 + detail * 0.28;
        float threshold = 1.0 - coverage;
        float mask = smoothstep(threshold, min(threshold + 0.22, 0.999), field);
        mask *= smoothstep(0.015, 0.12, ray.y);
        float light = 0.55 + 0.45 * clamp(dot(normalize(vec3(ray.x, 1.0, ray.z)), sun), 0.0, 1.0);
        cloud *= light * (0.75 + 0.25 * density);
        sky = mix(sky, cloud, mask * (0.45 + 0.55 * density));
    }
    if (ray.y < 0.0) {
        sky = mix(sky, uGroundColor.rgb, smoothstep(0.0, -0.05, ray.y));
    }
    FragColor = vec4(sky, 1.0);
}
)";

} // namespace

EnvironmentRenderer::EnvironmentRenderer(rhi::IDevice& device, ShaderSystem& shaders)
    : m_device(device)
{
    m_shader = shaders.compileGraphicsFromSource("M7:Sky", kSkyVert, kSkyFrag);
    rhi::GraphicsPipelineDesc desc;
    desc.shader = m_shader->sharedProgram();
    desc.topology = rhi::PrimitiveTopology::Triangles;
    desc.raster.cullMode = rhi::CullMode::None;
    desc.depthStencil.depthTestEnable = false;
    desc.depthStencil.depthWriteEnable = false;
    desc.blend.blendEnable = false;
    desc.debugName = "Pipeline:M7Sky";
    m_pipeline = m_device.createGraphicsPipeline(desc);
    rhi::BufferDesc ubo;
    ubo.size = sizeof(SkyUniforms);
    ubo.usage = rhi::BufferUsage::Uniform;
    ubo.memoryAccess = rhi::MemoryAccess::CpuToGpuDynamic;
    ubo.debugName = "UBO:M7Sky";
    m_uniforms = m_device.createBuffer(ubo);
}

void EnvironmentRenderer::renderSky(rhi::ICommandList& cmd,
                                    const world::EnvironmentFrame& environment,
                                    const RenderCameraSnapshot& camera, std::uint32_t width,
                                    std::uint32_t height)
{
    if (width == 0 || height == 0) {
        return;
    }
    SkyUniforms uniforms;
    const glm::mat4 viewProj = camera.unjitteredProj * camera.view;
    uniforms.invViewProj = glm::inverse(viewProj);
    uniforms.sunDirectionAndIntensity =
        glm::vec4(environment.sun.direction, environment.sunIntensity);
    uniforms.sunColor = glm::vec4(environment.sunColor, 1.0f);
    uniforms.skyZenith = glm::vec4(environment.skyZenith, 0.0f);
    uniforms.skyHorizon = glm::vec4(environment.skyHorizon, 0.0f);
    uniforms.groundColor = glm::vec4(environment.groundColor, 0.0f);
    uniforms.cloudColor = glm::vec4(environment.cloudColor, 1.0f);
    uniforms.cloudParams =
        glm::vec4(environment.cloudCoverage, environment.cloudDensity, 0.0f, 0.0f);
    uniforms.cloudWindAndTime =
        glm::vec4(environment.wind.x, environment.wind.z, environment.timeOfDayHours * 60.0f, 0.0f);
    m_uniforms->upload(0, sizeof(uniforms), &uniforms);
    cmd.setViewport(rhi::Viewport{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height),
                                  0.0f, 1.0f});
    cmd.bindPipeline(m_pipeline.get());
    cmd.bindUniformBuffer(0, m_uniforms.get());
    cmd.draw(3);
    ++m_drawCalls;
}

} // namespace ge::render
