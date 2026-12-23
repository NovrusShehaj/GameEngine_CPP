// engine/src/render/gpu_driven.cpp
#include "render/gpu_driven.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <utility>

namespace ge::render
{
namespace
{

const char* kGpuDrivenVert = R"(#version 460 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec4 aTangent;
layout(location = 3) in vec2 aUV0;

layout(std140, binding = 0) uniform FrameUniforms {
    mat4 uViewProj;
};

layout(std430, binding = 1) readonly buffer InstanceModels {
    mat4 uModels[];
};

out vec3 vNormal;
out vec2 vUV0;

void main() {
    mat4 model = uModels[gl_InstanceIndex];
    vec4 world = model * vec4(aPosition, 1.0);
    vNormal = mat3(transpose(inverse(model))) * aNormal;
    vUV0 = aUV0;
    gl_Position = uViewProj * world;
}
)";

const char* kGpuDrivenFrag = R"(#version 460 core
in vec3 vNormal;
in vec2 vUV0;
out vec4 FragColor;

void main() {
    vec3 n = normalize(vNormal);
    vec3 lightDir = normalize(vec3(0.35, 0.8, 0.5));
    float ndl = max(dot(n, lightDir), 0.0);
    vec3 albedo = vec3(0.62, 0.58, 0.50);
    vec3 color = albedo * (0.22 + 0.78 * ndl);
    FragColor = vec4(color, 1.0);
}
)";

const char* kHiZCullComp = R"(#version 460 core
layout(local_size_x = 64) in;

layout(std140, binding = 0) uniform CullUniforms {
    mat4 uViewProj;
    vec2 uScreenSize;
    uint uCount;
};

layout(r32f, binding = 0) uniform readonly image2D uHiZ;
// Matches HiZCuller::dispatch: one bounds buffer (min and max per instance) at
// binding 1 and the visibility output at binding 2. The dispatch bound only
// those two while the shader read max bounds at 2 and wrote to an unbound 3.
struct InstanceAabb {
    vec4 minimum;
    vec4 maximum;
};
layout(std430, binding = 1) readonly buffer InstanceBounds {
    InstanceAabb uBounds[];
};
layout(std430, binding = 2) writeonly buffer Visibility {
    uint uVisible[];
};

bool occluded(uint index) {
    vec3 mn = uBounds[index].minimum.xyz;
    vec3 mx = uBounds[index].maximum.xyz;
    vec4 clipMin = uViewProj * vec4(mn, 1.0);
    vec4 clipMax = uViewProj * vec4(mx, 1.0);
    if (clipMin.w <= 0.0 || clipMax.w <= 0.0) {
        return false;
    }
    vec3 ndcMin = clipMin.xyz / clipMin.w;
    vec3 ndcMax = clipMax.xyz / clipMax.w;
    vec2 uvMin = clamp((min(ndcMin.xy, ndcMax.xy) * 0.5 + 0.5), vec2(0.0), vec2(1.0));
    vec2 uvMax = clamp((max(ndcMin.xy, ndcMax.xy) * 0.5 + 0.5), vec2(0.0), vec2(1.0));
    ivec2 size = imageSize(uHiZ);
    ivec2 p0 = ivec2(uvMin * vec2(size));
    ivec2 p1 = ivec2(max(uvMax * vec2(size), vec2(p0)));
    p1 = min(p1, size - 1);
    float nearest = min(ndcMin.z, ndcMax.z) * 0.5 + 0.5;
    float occluder = 0.0;
    for (int y = p0.y; y <= p1.y; ++y) {
        for (int x = p0.x; x <= p1.x; ++x) {
            occluder = max(occluder, imageLoad(uHiZ, ivec2(x, y)).r);
        }
    }
    return nearest > occluder + 0.00005;
}

void main() {
    uint index = gl_GlobalInvocationID.x;
    if (index >= uCount) {
        return;
    }
    uVisible[index] = occluded(index) ? 0u : 1u;
}
)";

float maxAxisScale(const glm::mat4& m)
{
    const glm::vec3 x = glm::vec3(m[0]);
    const glm::vec3 y = glm::vec3(m[1]);
    const glm::vec3 z = glm::vec3(m[2]);
    return std::max({glm::length(x), glm::length(y), glm::length(z)});
}

std::array<glm::vec4, 6> extractFrustum(const glm::mat4& viewProj)
{
    const glm::mat4 t = glm::transpose(viewProj);
    return {t[3] + t[0], t[3] - t[0], t[3] + t[1], t[3] - t[1], t[3] + t[2], t[3] - t[2]};
}

bool sphereOutside(const std::array<glm::vec4, 6>& planes, const glm::vec3& center, float radius)
{
    for (const glm::vec4& plane : planes) {
        const float length = glm::length(glm::vec3(plane));
        if (length <= 1.0e-8f) {
            continue;
        }
        const glm::vec4 normalized = plane / length;
        if (glm::dot(glm::vec3(normalized), center) + normalized.w < -radius) {
            return true;
        }
    }
    return false;
}

} // namespace

// ---------------------------------------------------------------------------
// HiZPyramid
// ---------------------------------------------------------------------------
void HiZPyramid::reset()
{
    m_levels.clear();
    m_width = 0;
    m_height = 0;
    m_testCount = 0;
}

bool HiZPyramid::build(std::uint32_t width, std::uint32_t height,
                       std::span<const float> depthValues)
{
    reset();
    if (width == 0 || height == 0 ||
        depthValues.size() < static_cast<std::size_t>(width) * height) {
        return false;
    }
    m_width = width;
    m_height = height;
    Level base;
    base.width = width;
    base.height = height;
    base.values.assign(depthValues.begin(),
                       depthValues.begin() + static_cast<std::ptrdiff_t>(width) * height);
    m_levels.push_back(std::move(base));

    while (m_levels.back().width > 1 || m_levels.back().height > 1) {
        const Level& previous = m_levels.back();
        Level next;
        next.width = std::max(1u, previous.width / 2u);
        next.height = std::max(1u, previous.height / 2u);
        next.values.assign(static_cast<std::size_t>(next.width) * next.height, 0.0f);
        for (std::uint32_t y = 0; y < next.height; ++y) {
            for (std::uint32_t x = 0; x < next.width; ++x) {
                float maximum = 0.0f;
                for (std::uint32_t oy = 0; oy < 2; ++oy) {
                    for (std::uint32_t ox = 0; ox < 2; ++ox) {
                        const std::uint32_t sx = std::min(x * 2u + ox, previous.width - 1u);
                        const std::uint32_t sy = std::min(y * 2u + oy, previous.height - 1u);
                        maximum = std::max(
                            maximum,
                            previous.values[static_cast<std::size_t>(sy) * previous.width + sx]);
                    }
                }
                next.values[static_cast<std::size_t>(y) * next.width + x] = maximum;
            }
        }
        m_levels.push_back(std::move(next));
    }
    return true;
}

const std::vector<float>& HiZPyramid::level(std::uint32_t mip) const
{
    static const std::vector<float> empty;
    if (m_levels.empty()) {
        return empty;
    }
    return m_levels[std::min<std::size_t>(mip, m_levels.size() - 1)].values;
}

bool HiZPyramid::testAABB(const glm::vec3& boundsMin, const glm::vec3& boundsMax,
                          const glm::mat4& viewProj) const
{
    ++m_testCount;
    if (m_levels.empty()) {
        return true;
    }
    const glm::vec3 corners[8] = {
        {boundsMin.x, boundsMin.y, boundsMin.z}, {boundsMax.x, boundsMin.y, boundsMin.z},
        {boundsMin.x, boundsMax.y, boundsMin.z}, {boundsMax.x, boundsMax.y, boundsMin.z},
        {boundsMin.x, boundsMin.y, boundsMax.z}, {boundsMax.x, boundsMin.y, boundsMax.z},
        {boundsMin.x, boundsMax.y, boundsMax.z}, {boundsMax.x, boundsMax.y, boundsMax.z},
    };
    float minX = 1.0e30f;
    float minY = 1.0e30f;
    float minZ = 1.0e30f;
    float maxX = -1.0e30f;
    float maxY = -1.0e30f;
    for (const glm::vec3& corner : corners) {
        const glm::vec4 clip = viewProj * glm::vec4(corner, 1.0f);
        if (clip.w <= 1.0e-6f) {
            return true; // crosses the camera plane: conservatively visible
        }
        const glm::vec3 ndc = glm::vec3(clip) / clip.w;
        minX = std::min(minX, ndc.x);
        minY = std::min(minY, ndc.y);
        minZ = std::min(minZ, ndc.z);
        maxX = std::max(maxX, ndc.x);
        maxY = std::max(maxY, ndc.y);
    }
    if (maxX < -1.0f || minX > 1.0f || maxY < -1.0f || minY > 1.0f) {
        return true;
    }
    const auto toPixelX = [&](float ndc) {
        return static_cast<std::uint32_t>(
            glm::clamp((ndc * 0.5f + 0.5f) * static_cast<float>(m_width), 0.0f,
                       static_cast<float>(m_width - 1)));
    };
    const auto toPixelY = [&](float ndc) {
        return static_cast<std::uint32_t>(
            glm::clamp((ndc * 0.5f + 0.5f) * static_cast<float>(m_height), 0.0f,
                       static_cast<float>(m_height - 1)));
    };
    const std::uint32_t x0 = toPixelX(minX);
    const std::uint32_t x1 = toPixelX(maxX);
    const std::uint32_t y0 = toPixelY(minY);
    const std::uint32_t y1 = toPixelY(maxY);
    const std::vector<float>& depth = m_levels[0].values;
    float occluder = 0.0f;
    for (std::uint32_t y = y0; y <= y1; ++y) {
        for (std::uint32_t x = x0; x <= x1; ++x) {
            occluder = std::max(occluder, depth[static_cast<std::size_t>(y) * m_width + x]);
        }
    }
    const float nearest = glm::clamp(minZ * 0.5f + 0.5f, 0.0f, 1.0f);
    return nearest <= occluder + 0.00005f;
}

// ---------------------------------------------------------------------------
// HiZCuller
// ---------------------------------------------------------------------------
HiZCuller::HiZCuller(rhi::IDevice& device, ShaderSystem& shaders) : m_device(device)
{
    m_shader = shaders.compileComputeFromSource("M7:HiZCull", kHiZCullComp);
    rhi::ComputePipelineDesc desc;
    desc.shader = m_shader->sharedProgram();
    desc.debugName = "Pipeline:HiZCull";
    m_pipeline = m_device.createComputePipeline(desc);

    rhi::BufferDesc ubo;
    ubo.size = sizeof(glm::mat4) + sizeof(glm::vec2) + sizeof(std::uint32_t) + 16u;
    ubo.usage = rhi::BufferUsage::Uniform;
    ubo.memoryAccess = rhi::MemoryAccess::CpuToGpuDynamic;
    ubo.debugName = "UBO:HiZCull";
    m_uniforms = m_device.createBuffer(ubo);
}

void HiZCuller::dispatch(rhi::ICommandList& cmd, rhi::ITexture* hiZTexture,
                         const rhi::IBuffer* instanceBounds, rhi::IBuffer* visibility,
                         std::uint32_t count, const glm::mat4& viewProj)
{
    if (hiZTexture == nullptr || instanceBounds == nullptr || visibility == nullptr || count == 0) {
        return;
    }
    struct alignas(16) Uniforms {
        glm::mat4 viewProj;
        glm::vec2 screenSize;
        std::uint32_t count;
        std::uint32_t padding = 0;
    } uniforms;
    uniforms.viewProj = viewProj;
    uniforms.screenSize = glm::vec2(static_cast<float>(hiZTexture->width()),
                                    static_cast<float>(hiZTexture->height()));
    uniforms.count = count;
    m_uniforms->upload(0, sizeof(uniforms), &uniforms);

    cmd.bindPipeline(m_pipeline.get());
    cmd.bindUniformBuffer(0, m_uniforms.get());
    cmd.bindImageTexture(0, hiZTexture, 0, false, 0, rhi::ImageAccess::ReadOnly,
                         rhi::TextureFormat::R32F);
    cmd.bindStorageBuffer(1, instanceBounds);
    cmd.bindStorageBuffer(2, visibility);
    cmd.dispatchCompute((count + 63u) / 64u, 1, 1);
    cmd.memoryBarrier(rhi::MemoryBarrierFlags::ShaderStorage);
    ++m_dispatchCount;
}

void appendFoliageInstances(const world::FoliageSystem& foliage,
                            std::span<const std::uint32_t> speciesMeshes,
                            const glm::dvec3& cameraPosition, std::vector<GpuDrivenInstance>& out)
{
    for (const world::FoliageDrawInstance& draw : foliage.visibleInstances()) {
        if (draw.species >= speciesMeshes.size()) {
            continue;
        }
        const std::uint32_t mesh = speciesMeshes[draw.species];
        if (mesh == 0xFFFFFFFFu) {
            continue;
        }
        GpuDrivenInstance instance;
        instance.mesh = mesh;
        instance.world = draw.cameraRelativeModel;
        instance.world[3] += glm::vec4(glm::vec3(cameraPosition), 0.0f);
        instance.maxDrawDistance = 2000.0f;
        out.push_back(instance);
    }
}

// ---------------------------------------------------------------------------
// GpuDrivenRenderer
// ---------------------------------------------------------------------------
GpuDrivenRenderer::GpuDrivenRenderer(rhi::IDevice& device, JobSystem& jobs, ShaderSystem& shaders,
                                     GpuDrivenConfig config)
    : m_device(device), m_jobs(jobs), m_shaders(shaders), m_config(config)
{
    (void)m_jobs;
    buildPipelines();
    rhi::BufferDesc ubo;
    ubo.size = sizeof(FrameUniforms);
    ubo.usage = rhi::BufferUsage::Uniform;
    ubo.memoryAccess = rhi::MemoryAccess::CpuToGpuDynamic;
    ubo.debugName = "UBO:GpuDrivenFrame";
    m_frameUbo = m_device.createBuffer(ubo);
}

void GpuDrivenRenderer::buildPipelines()
{
    m_shader = m_shaders.compileGraphicsFromSource("M7:GpuDriven", kGpuDrivenVert, kGpuDrivenFrag);
    rhi::GraphicsPipelineDesc desc;
    desc.shader = m_shader->sharedProgram();
    desc.vertexLayout = Vertex::layout();
    desc.topology = rhi::PrimitiveTopology::Triangles;
    desc.raster.cullMode = rhi::CullMode::Back;
    desc.depthStencil.depthTestEnable = true;
    desc.depthStencil.depthWriteEnable = true;
    desc.depthStencil.depthCompareOp = rhi::CompareOp::LessEqual;
    desc.blend.blendEnable = false;
    desc.debugName = "Pipeline:GpuDriven";
    m_pipeline = m_device.createGraphicsPipeline(desc);
}

std::uint32_t GpuDrivenRenderer::addMesh(const std::shared_ptr<Mesh>& mesh)
{
    if (!mesh) {
        return 0xFFFFFFFFu;
    }
    if (m_meshes.size() >= m_config.maxMeshLods) {
        return 0xFFFFFFFFu;
    }
    m_meshes.push_back({mesh});
    return static_cast<std::uint32_t>(m_meshes.size() - 1);
}

void GpuDrivenRenderer::clearMeshes()
{
    m_meshes.clear();
    m_groups.clear();
    m_commands.clear();
}

void GpuDrivenRenderer::setInstances(std::vector<GpuDrivenInstance> instances)
{
    if (instances.size() > m_config.maxInstances) {
        instances.resize(m_config.maxInstances);
    }
    m_instances = std::move(instances);
}

void GpuDrivenRenderer::ensureInstanceCapacity(std::size_t count)
{
    if (m_instanceBuffer && count <= m_instanceCapacity) {
        return;
    }
    m_instanceCapacity =
        std::max<std::size_t>(count, std::max<std::size_t>(m_instanceCapacity * 2u, 1024u));
    rhi::BufferDesc desc;
    desc.size = m_instanceCapacity * sizeof(glm::mat4);
    desc.usage = rhi::BufferUsage::Storage;
    desc.memoryAccess = rhi::MemoryAccess::CpuToGpuDynamic;
    desc.debugName = "SSBO:GpuDrivenInstances";
    m_instanceBuffer = m_device.createBuffer(desc);
}

void GpuDrivenRenderer::update(const RenderCameraSnapshot& camera, const HiZPyramid* hiZ)
{
    m_groups.clear();
    m_commands.clear();
    m_stats = {};
    m_stats.residentInstances = static_cast<std::uint32_t>(m_instances.size());
    if (m_instances.empty() || m_meshes.empty()) {
        return;
    }

    const glm::mat4 viewProj = camera.unjitteredProj * camera.view;
    m_lastViewProj = viewProj;
    const auto planes = extractFrustum(viewProj);
    const glm::vec3 cameraPos(static_cast<float>(camera.worldPosition.x),
                              static_cast<float>(camera.worldPosition.y),
                              static_cast<float>(camera.worldPosition.z));

    struct Visible {
        std::uint32_t mesh = 0;
        std::uint32_t lod = 0;
        std::uint32_t instance = 0;
        glm::mat4 relativeModel{1.0f};
        float distance = 0.0f;
    };
    std::vector<Visible> visible;
    visible.reserve(m_instances.size());

    for (std::size_t i = 0; i < m_instances.size(); ++i) {
        const GpuDrivenInstance& instance = m_instances[i];
        if (instance.mesh >= m_meshes.size() || !m_meshes[instance.mesh].mesh) {
            ++m_stats.culledDistance;
            continue;
        }
        const Mesh& mesh = *m_meshes[instance.mesh].mesh;
        glm::mat4 relative = instance.world;
        const glm::vec3 worldTranslation(relative[3]);
        const glm::vec3 relativeTranslation = worldTranslation - cameraPos;
        relative[3] = glm::vec4(relativeTranslation, 1.0f);

        const glm::vec3 localCenter = mesh.localBounds().center();
        const glm::vec3 center = glm::vec3(relative * glm::vec4(localCenter, 1.0f));
        const float radius = std::max(mesh.boundingRadius() * maxAxisScale(relative), 0.01f);
        const float distance = glm::length(center);
        if (distance > instance.maxDrawDistance + radius) {
            ++m_stats.culledDistance;
            continue;
        }
        if (sphereOutside(planes, center, radius)) {
            ++m_stats.culledFrustum;
            continue;
        }
        if (m_config.enableHiZ && hiZ != nullptr && !hiZ->empty()) {
            const AABB& bounds = mesh.localBounds();
            glm::vec3 relativeMin(std::numeric_limits<float>::max());
            glm::vec3 relativeMax(std::numeric_limits<float>::lowest());
            for (int corner = 0; corner < 8; ++corner) {
                const glm::vec3 local((corner & 1) != 0 ? bounds.max.x : bounds.min.x,
                                      (corner & 2) != 0 ? bounds.max.y : bounds.min.y,
                                      (corner & 4) != 0 ? bounds.max.z : bounds.min.z);
                const glm::vec3 p = glm::vec3(relative * glm::vec4(local, 1.0f));
                relativeMin = glm::min(relativeMin, p);
                relativeMax = glm::max(relativeMax, p);
            }
            if (!hiZ->testAABB(relativeMin, relativeMax, viewProj)) {
                ++m_stats.culledHiZ;
                continue;
            }
        }

        const std::uint32_t lod = mesh.selectLod(distance, radius);
        visible.push_back({instance.mesh, lod, static_cast<std::uint32_t>(i), relative, distance});
    }

    std::sort(visible.begin(), visible.end(), [](const Visible& a, const Visible& b) {
        if (a.mesh != b.mesh) {
            return a.mesh < b.mesh;
        }
        if (a.lod != b.lod) {
            return a.lod < b.lod;
        }
        return a.distance < b.distance;
    });

    ensureInstanceCapacity(visible.size());
    std::vector<glm::mat4> models;
    models.reserve(visible.size());

    std::map<std::pair<std::uint32_t, std::uint32_t>, Group> groups;
    for (const Visible& entry : visible) {
        const std::uint32_t firstInstance = static_cast<std::uint32_t>(models.size());
        models.push_back(entry.relativeModel);
        auto [it, inserted] = groups.emplace(std::make_pair(entry.mesh, entry.lod), Group{});
        Group& group = it->second;
        if (inserted) {
            group.mesh = entry.mesh;
            group.lod = entry.lod;
            group.firstInstance = firstInstance;
            group.commands.clear();
            const MeshLodGpu& lod = m_meshes[entry.mesh].mesh->lod(entry.lod);
            if (lod.subMeshes.empty()) {
                rhi::DrawIndexedIndirectCommand command;
                command.indexCount = lod.indexCount;
                command.instanceCount = 1;
                command.firstIndex = 0;
                command.baseVertex = 0;
                command.firstInstance = firstInstance;
                group.commands.push_back(command);
            } else {
                for (const SubMesh& sub : lod.subMeshes) {
                    rhi::DrawIndexedIndirectCommand command;
                    command.indexCount = sub.indexCount;
                    command.instanceCount = 1;
                    command.firstIndex = sub.firstIndex;
                    command.baseVertex = sub.baseVertex;
                    command.firstInstance = firstInstance;
                    group.commands.push_back(command);
                }
            }
        } else {
            // Same mesh/LOD group: one more instance across every submesh
            // command, sharing the contiguous instance range.
            for (rhi::DrawIndexedIndirectCommand& command : group.commands) {
                command.instanceCount += 1;
            }
        }
    }

    m_stats.visibleInstances = static_cast<std::uint32_t>(models.size());
    if (!models.empty()) {
        m_instanceBuffer->upload(0, models.size() * sizeof(glm::mat4), models.data());
        m_stats.instanceBufferBytes = models.size() * sizeof(glm::mat4);
    }

    for (auto& [key, group] : groups) {
        rhi::BufferDesc desc;
        desc.size = group.commands.size() * sizeof(rhi::DrawIndexedIndirectCommand);
        desc.usage = rhi::BufferUsage::Indirect | rhi::BufferUsage::TransferDst;
        desc.memoryAccess = rhi::MemoryAccess::CpuToGpuDynamic;
        desc.debugName = "Buffer:GpuDrivenIndirect";
        group.indirectBuffer = m_device.createBuffer(desc);
        group.indirectBuffer->upload(0, desc.size, group.commands.data());
        m_stats.indirectCommands += static_cast<std::uint32_t>(group.commands.size());
        m_commands.insert(m_commands.end(), group.commands.begin(), group.commands.end());
        m_groups.push_back(group);
    }
    m_groups.shrink_to_fit();
    m_stats.drawCalls = static_cast<std::uint32_t>(m_groups.size());
}

void GpuDrivenRenderer::record(rhi::ICommandList& cmd)
{
    if (m_groups.empty() || !m_pipeline || !m_instanceBuffer) {
        return;
    }
    FrameUniforms uniforms;
    // The update() path already transformed instances into camera-relative
    // space; the camera matrix is the caller's snapshot. Store it in the UBO.
    // `update` leaves the viewProj in the caller's snapshot; derive it here
    // from the last camera by keeping it in the instance data? We instead use
    // the value supplied through update via a member copy.
    uniforms.viewProj = m_lastViewProj;
    m_frameUbo->upload(0, sizeof(uniforms), &uniforms);
    cmd.bindPipeline(m_pipeline.get());
    cmd.bindUniformBuffer(0, m_frameUbo.get());
    cmd.bindStorageBuffer(1, m_instanceBuffer.get());
    for (const Group& group : m_groups) {
        if (!group.indirectBuffer || group.commands.empty()) {
            continue;
        }
        const MeshLodGpu& lod = m_meshes[group.mesh].mesh->lod(group.lod);
        cmd.bindVertexBuffer(0, lod.vertexBuffer.get());
        cmd.bindIndexBuffer(lod.indexBuffer.get());
        cmd.drawIndexedIndirect(group.indirectBuffer.get(), 0,
                                static_cast<std::uint32_t>(group.commands.size()));
    }
}

} // namespace ge::render
