// engine/src/render/clustered_lighting.cpp
// M3-05 Clustered Forward+ GPU compute light culling implementation.
#include "render/clustered_lighting.h"

#include <algorithm>
#include <cmath>

namespace ge::render
{

namespace
{

const char* kClusterCullComputeGlsl = R"(#version 460 core
layout(local_size_x = 16, local_size_y = 9, local_size_z = 1) in;

struct PointSpotLight {
    vec4 posAndRange;
    vec4 viewPosAndType;
    vec4 colorAndIntensity;
    vec4 dirAndInnerCos;
    vec4 viewDirAndOuterCos;
    vec4 shadowAtlasRect;
    mat4 shadowViewProj;
};

layout(std430, binding = 1) readonly buffer LightBuffer {
    PointSpotLight lights[];
};

layout(std430, binding = 2) writeonly buffer ClusterGridBuffer {
    uvec2 clusterGrid[];
};

layout(std430, binding = 3) writeonly buffer ClusterIndexBuffer {
    uint clusterLightIndices[];
};

uniform mat4 uInvProj;
uniform vec2 uNearFar;       // x = nearZ, y = farZ
uniform vec4 uGridDims;      // x = tilesX, y = tilesY, z = slicesZ, w = maxLightsPerCluster
uniform int uLightCount;

vec3 screenUvToView(vec2 uv, float ndcZ) {
    vec4 clip = vec4(uv * 2.0 - 1.0, ndcZ, 1.0);
    vec4 view = uInvProj * clip;
    return view.xyz / max(abs(view.w), 1e-6);
}

vec3 linePlaneIntersectZ(vec3 dirFromOrigin, float viewZ) {
    float t = viewZ / min(dirFromOrigin.z, -1e-6);
    return dirFromOrigin * t;
}

bool sphereIntersectsAabb(vec3 center, float radius, vec3 boxMin, vec3 boxMax) {
    vec3 clamped = clamp(center, boxMin, boxMax);
    vec3 delta = center - clamped;
    return dot(delta, delta) <= (radius * radius);
}

void main() {
    uvec3 gid = gl_GlobalInvocationID;
    uvec4 gridDims = uvec4(uGridDims + vec4(0.5));
    if (gid.x >= gridDims.x || gid.y >= gridDims.y || gid.z >= gridDims.z) {
        return;
    }

    uint clusterIndex = (gid.z * gridDims.y + gid.y) * gridDims.x + gid.x;
    uint maxPerCluster = gridDims.w;
    uint baseOffset = clusterIndex * maxPerCluster;

    vec2 uvMin = vec2(gid.xy) / vec2(gridDims.xy);
    vec2 uvMax = vec2(gid.xy + uvec2(1u)) / vec2(gridDims.xy);

    // View-space rays on the far plane (OpenGL right-handed camera looks down -Z)
    vec3 farBL = screenUvToView(uvMin, 1.0);
    vec3 farTR = screenUvToView(uvMax, 1.0);
    vec3 farTL = screenUvToView(vec2(uvMin.x, uvMax.y), 1.0);
    vec3 farBR = screenUvToView(vec2(uvMax.x, uvMin.y), 1.0);

    float nearZ = uNearFar.x;
    float farZ  = uNearFar.y;
    float ratio = farZ / max(nearZ, 1e-4);
    float sliceNear = -nearZ * pow(ratio, float(gid.z) / float(gridDims.z));
    float sliceFar  = -nearZ * pow(ratio, float(gid.z + 1u) / float(gridDims.z));

    vec3 p0 = linePlaneIntersectZ(farBL, sliceNear);
    vec3 p1 = linePlaneIntersectZ(farTR, sliceNear);
    vec3 p2 = linePlaneIntersectZ(farTL, sliceNear);
    vec3 p3 = linePlaneIntersectZ(farBR, sliceNear);
    vec3 p4 = linePlaneIntersectZ(farBL, sliceFar);
    vec3 p5 = linePlaneIntersectZ(farTR, sliceFar);
    vec3 p6 = linePlaneIntersectZ(farTL, sliceFar);
    vec3 p7 = linePlaneIntersectZ(farBR, sliceFar);

    vec3 aabbMin = min(min(min(p0, p1), min(p2, p3)), min(min(p4, p5), min(p6, p7)));
    vec3 aabbMax = max(max(max(p0, p1), max(p2, p3)), max(max(p4, p5), max(p6, p7)));

    uint count = 0u;
    for (uint i = 0u; i < uint(max(0, uLightCount)) && count < maxPerCluster; ++i) {
        vec3 lightViewPos = lights[i].viewPosAndType.xyz;
        float range = lights[i].posAndRange.w;
        if (!sphereIntersectsAabb(lightViewPos, range, aabbMin, aabbMax)) {
            continue;
        }

        // Additional conservative bounding-sphere / half-space test for spot lights
        if (lights[i].viewPosAndType.w > 1.5) {
            vec3 spotDir = normalize(lights[i].viewDirAndOuterCos.xyz);
            float outerCos = lights[i].viewDirAndOuterCos.w;
            vec3 boxCenter = 0.5 * (aabbMin + aabbMax);
            float boxRadius = length(0.5 * (aabbMax - aabbMin));
            vec3 toBox = boxCenter - lightViewPos;
            float dist = length(toBox);
            if (dist > boxRadius + 1e-4) {
                float sinCone = sqrt(max(0.0, 1.0 - outerCos * outerCos));
                // Reject if entire cluster bounding sphere lies behind the spot cone
                float proj = dot(toBox, spotDir);
                if (proj < -boxRadius) {
                    continue;
                }
                // Cone-sphere test
                float coneDist = proj * outerCos + sqrt(max(0.0, dist * dist - proj * proj)) * sinCone;
                if (dist - proj > 0.0 && proj < 0.0 && coneDist < -boxRadius) {
                    continue;
                }
            }
        }

        clusterLightIndices[baseOffset + count] = i;
        ++count;
    }

    clusterGrid[clusterIndex] = uvec2(baseOffset, count);
}
)";

} // namespace

ClusteredLightManager::ClusteredLightManager(rhi::IDevice& device, ShaderSystem& shaders,
                                             ClusterGridConfig config)
    : m_device(device), m_config(config)
{
    m_cullShader = shaders.compileComputeFromSource("ClusterLightCull", kClusterCullComputeGlsl);

    rhi::ComputePipelineDesc pipeDesc;
    pipeDesc.shader = m_cullShader->sharedProgram();
    pipeDesc.debugName = "Pipeline:ClusterLightCull";
    m_cullPipeline = m_device.createComputePipeline(pipeDesc);

    m_locInvProj = m_cullShader->uniformLocation("uInvProj");
    m_locNearFar = m_cullShader->uniformLocation("uNearFar");
    m_locGridDims = m_cullShader->uniformLocation("uGridDims");
    m_locLightCount = m_cullShader->uniformLocation("uLightCount");

    rhi::BufferDesc lightDesc;
    lightDesc.size = static_cast<std::size_t>(m_config.maxLights) * sizeof(GpuPointSpotLight);
    lightDesc.usage = rhi::BufferUsage::Storage;
    lightDesc.memoryAccess = rhi::MemoryAccess::CpuToGpuPersistent;
    lightDesc.debugName = "SSBO:PointSpotLights";
    m_lightSsbo = m_device.createBuffer(lightDesc);

    rhi::BufferDesc gridDesc;
    gridDesc.size = static_cast<std::size_t>(m_config.totalClusters()) * sizeof(glm::uvec2);
    gridDesc.usage = rhi::BufferUsage::Storage | rhi::BufferUsage::TransferSrc;
    gridDesc.memoryAccess = rhi::MemoryAccess::GpuOnly;
    gridDesc.debugName = "SSBO:ClusterGrid";
    m_clusterGridSsbo = m_device.createBuffer(gridDesc);

    rhi::BufferDesc idxDesc;
    idxDesc.size = static_cast<std::size_t>(m_config.totalClusters()) *
                   m_config.maxLightsPerCluster * sizeof(std::uint32_t);
    idxDesc.usage = rhi::BufferUsage::Storage;
    idxDesc.memoryAccess = rhi::MemoryAccess::GpuOnly;
    idxDesc.debugName = "SSBO:ClusterLightIndices";
    m_lightIndexSsbo = m_device.createBuffer(idxDesc);
}

void ClusteredLightManager::uploadLights(const std::vector<GpuPointSpotLight>& lights)
{
    const auto clampedCount =
        static_cast<std::uint32_t>(std::min<std::size_t>(lights.size(), m_config.maxLights));
    m_activeLightCount = clampedCount;
    if (clampedCount > 0) {
        m_lightSsbo->upload(0, static_cast<std::size_t>(clampedCount) * sizeof(GpuPointSpotLight),
                            lights.data());
    }
}

glm::vec2 ClusteredLightManager::computeLogDepthScaleBias(float nearZ, float farZ) const noexcept
{
    const float safeNear = std::max(1e-3f, nearZ);
    const float safeFar = std::max(safeNear + 0.1f, farZ);
    const float logRatio = std::log(safeFar / safeNear);
    const float slices = static_cast<float>(m_config.slicesZ);
    const float scale = slices / logRatio;
    const float bias = -slices * std::log(safeNear) / logRatio;
    return glm::vec2(scale, bias);
}

void ClusteredLightManager::dispatchClusterCull(rhi::ICommandList& cmd, const glm::mat4& invProj,
                                                float nearZ, float farZ,
                                                std::uint32_t /*screenWidth*/,
                                                std::uint32_t /*screenHeight*/)
{
    cmd.bindPipeline(m_cullPipeline.get());
    cmd.bindStorageBuffer(1, m_lightSsbo.get());
    cmd.bindStorageBuffer(2, m_clusterGridSsbo.get());
    cmd.bindStorageBuffer(3, m_lightIndexSsbo.get());

    cmd.setUniformMat4(m_locInvProj, invProj);
    cmd.setUniformVec2(m_locNearFar,
                       glm::vec2(std::max(1e-3f, nearZ), std::max(nearZ + 0.1f, farZ)));
    cmd.setUniformVec4(m_locGridDims, glm::vec4(static_cast<float>(m_config.tilesX),
                                                static_cast<float>(m_config.tilesY),
                                                static_cast<float>(m_config.slicesZ),
                                                static_cast<float>(m_config.maxLightsPerCluster)));
    cmd.setUniformInt(m_locLightCount, static_cast<std::int32_t>(m_activeLightCount));
    const std::uint32_t groupsX = (m_config.tilesX + 15u) / 16u;
    const std::uint32_t groupsY = (m_config.tilesY + 8u) / 9u;
    const std::uint32_t groupsZ = m_config.slicesZ;
    cmd.dispatchCompute(groupsX, groupsY, groupsZ);
    cmd.memoryBarrier(rhi::MemoryBarrierFlags::ShaderStorage);
}

void ClusteredLightManager::bindForShading(rhi::ICommandList& cmd) const
{
    cmd.bindStorageBuffer(1, m_lightSsbo.get());
    cmd.bindStorageBuffer(2, m_clusterGridSsbo.get());
    cmd.bindStorageBuffer(3, m_lightIndexSsbo.get());
}

std::vector<glm::uvec2> ClusteredLightManager::readbackClusterGrid() const
{
    std::vector<glm::uvec2> grid(m_config.totalClusters(), glm::uvec2(0u));
    m_clusterGridSsbo->download(0, grid.size() * sizeof(glm::uvec2), grid.data());
    return grid;
}

} // namespace ge::render
