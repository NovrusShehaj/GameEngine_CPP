// engine/src/render/terrain_renderer.cpp
#include "render/terrain_renderer.h"

#include <algorithm>
#include <array>
#include <cstddef>

namespace ge::render
{
namespace
{

const char* kTerrainVert = R"(#version 460 core
layout(location = 0) in vec3 aPosition;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;
layout(location = 3) in vec4 aSplat;

layout(std140, binding = 0) uniform TerrainUniforms {
    mat4 uViewProj;
    vec3 uTerrainOffset;
    float uPadding;
    vec4 uTiling;
};

out vec3 vNormal;
out vec2 vUv;
out vec4 vSplat;

void main() {
    vNormal = aNormal;
    vUv = aUv;
    vSplat = aSplat;
    gl_Position = uViewProj * vec4(aPosition + uTerrainOffset, 1.0);
}
)";

const char* kTerrainFrag = R"(#version 460 core
layout(binding = 0) uniform sampler2D uAlbedo0;
layout(binding = 1) uniform sampler2D uAlbedo1;
layout(binding = 2) uniform sampler2D uAlbedo2;
layout(binding = 3) uniform sampler2D uAlbedo3;

layout(std140, binding = 0) uniform TerrainUniforms {
    mat4 uViewProj;
    vec3 uTerrainOffset;
    float uPadding;
    vec4 uTiling;
};

in vec3 vNormal;
in vec2 vUv;
in vec4 vSplat;
out vec4 FragColor;

void main() {
    vec4 w = vSplat / max(vSplat.x + vSplat.y + vSplat.z + vSplat.w, 1e-5);
    vec3 albedo = texture(uAlbedo0, vUv * uTiling.x).rgb * w.x +
                  texture(uAlbedo1, vUv * uTiling.y).rgb * w.y +
                  texture(uAlbedo2, vUv * uTiling.z).rgb * w.z +
                  texture(uAlbedo3, vUv * uTiling.w).rgb * w.w;
    vec3 n = normalize(vNormal);
    vec3 lightDir = normalize(vec3(0.35, 0.85, 0.4));
    float ndl = max(dot(n, lightDir), 0.0);
    vec3 color = albedo * (0.18 + 0.82 * ndl);
    FragColor = vec4(color, 1.0);
}
)";

struct alignas(16) TerrainUniforms {
    glm::mat4 viewProj{1.0f};
    glm::vec3 terrainOffset{0.0f};
    float padding = 0.0f;
    glm::vec4 tiling{0.05f};
};

rhi::VertexLayoutDesc terrainLayout()
{
    rhi::VertexLayoutDesc desc;
    desc.bindings.push_back(rhi::VertexBinding{0, sizeof(world::TerrainVertex), false});
    desc.attributes = {
        rhi::VertexAttribute{0, 0, rhi::VertexFormat::Float3,
                             static_cast<std::uint32_t>(offsetof(world::TerrainVertex, position))},
        rhi::VertexAttribute{1, 0, rhi::VertexFormat::Float3,
                             static_cast<std::uint32_t>(offsetof(world::TerrainVertex, normal))},
        rhi::VertexAttribute{2, 0, rhi::VertexFormat::Float2,
                             static_cast<std::uint32_t>(offsetof(world::TerrainVertex, uv))},
        rhi::VertexAttribute{3, 0, rhi::VertexFormat::Float4,
                             static_cast<std::uint32_t>(offsetof(world::TerrainVertex, splat))},
    };
    return desc;
}

} // namespace

TerrainRenderer::TerrainRenderer(rhi::IDevice& device, ShaderSystem& shaders)
    : m_device(device), m_shaders(shaders)
{
    buildPipelines();
    rhi::BufferDesc ubo;
    ubo.size = sizeof(TerrainUniforms);
    ubo.usage = rhi::BufferUsage::Uniform;
    ubo.memoryAccess = rhi::MemoryAccess::CpuToGpuDynamic;
    ubo.debugName = "UBO:Terrain";
    m_uniforms = m_device.createBuffer(ubo);
    const std::uint8_t white[4] = {255, 255, 255, 255};
    rhi::TextureDesc whiteDesc;
    whiteDesc.width = 1;
    whiteDesc.height = 1;
    whiteDesc.format = rhi::TextureFormat::SRGB8_ALPHA8;
    whiteDesc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
    whiteDesc.debugName = "Texture:TerrainWhite";
    m_white = m_device.createTexture(whiteDesc, white, sizeof(white));
    rhi::SamplerDesc samplerDesc;
    samplerDesc.minFilter = rhi::FilterMode::Linear;
    samplerDesc.magFilter = rhi::FilterMode::Linear;
    samplerDesc.wrapU = rhi::WrapMode::Repeat;
    samplerDesc.wrapV = rhi::WrapMode::Repeat;
    samplerDesc.debugName = "Sampler:Terrain";
    m_sampler = m_device.createSampler(samplerDesc);
}

TerrainRenderer::~TerrainRenderer() = default;

void TerrainRenderer::buildPipelines()
{
    m_shader = m_shaders.compileGraphicsFromSource("M7:Terrain", kTerrainVert, kTerrainFrag);
    rhi::GraphicsPipelineDesc desc;
    desc.shader = m_shader->sharedProgram();
    desc.vertexLayout = terrainLayout();
    desc.topology = rhi::PrimitiveTopology::Triangles;
    desc.raster.cullMode = rhi::CullMode::Back;
    desc.depthStencil.depthTestEnable = true;
    desc.depthStencil.depthWriteEnable = true;
    desc.depthStencil.depthCompareOp = rhi::CompareOp::LessEqual;
    desc.blend.blendEnable = false;
    desc.debugName = "Pipeline:Terrain";
    m_pipeline = m_device.createGraphicsPipeline(desc);
}

void TerrainRenderer::invalidateCache()
{
    m_cache.clear();
    m_terrainHash = 0;
}

TerrainRenderer::PatchBuffers* TerrainRenderer::ensurePatch(const world::TerrainData& terrain,
                                                            const world::TerrainLodConfig& lod,
                                                            const world::TerrainPatch& patch)
{
    const PatchKey key{patch.sampleX, patch.sampleZ, patch.sampleExtent, patch.lod};
    auto it = m_cache.find(key);
    if (it != m_cache.end()) {
        ++m_stats.cacheHits;
        return &it->second;
    }
    world::TerrainMeshData mesh = world::buildTerrainPatchMesh(terrain, lod, patch);
    if (mesh.vertices.empty() || mesh.indices.empty()) {
        return nullptr;
    }
    PatchBuffers buffers;
    rhi::BufferDesc vb;
    vb.size = mesh.vertices.size() * sizeof(world::TerrainVertex);
    vb.usage = rhi::BufferUsage::Vertex;
    vb.memoryAccess = rhi::MemoryAccess::CpuToGpuDynamic;
    vb.debugName = "VB:TerrainPatch";
    buffers.vertices = m_device.createBuffer(vb, mesh.vertices.data());
    rhi::BufferDesc ib;
    ib.size = mesh.indices.size() * sizeof(std::uint32_t);
    ib.usage = rhi::BufferUsage::Index;
    ib.memoryAccess = rhi::MemoryAccess::CpuToGpuDynamic;
    ib.debugName = "IB:TerrainPatch";
    buffers.indices = m_device.createBuffer(ib, mesh.indices.data());
    buffers.indexCount = static_cast<std::uint32_t>(mesh.indices.size());
    m_stats.verticesUploaded += mesh.vertices.size();
    auto [inserted, _] = m_cache.emplace(key, std::move(buffers));
    (void)_;
    return &inserted->second;
}

void TerrainRenderer::render(rhi::ICommandList& cmd, const world::TerrainData& terrain,
                             const world::TerrainLodConfig& lod, const RenderCameraSnapshot& camera,
                             const std::array<rhi::ITexture*, 4>& albedoTextures,
                             std::uint32_t viewportHeight)
{
    m_stats = {};
    if (!terrain.valid()) {
        return;
    }
    const glm::mat4 viewProj = camera.unjitteredProj * camera.view;
    const std::vector<world::TerrainPatch> patches = world::selectTerrainLodPatches(
        terrain, lod, camera.worldPosition, viewProj, viewportHeight);
    if (patches.empty()) {
        return;
    }
    TerrainUniforms uniforms;
    uniforms.viewProj = viewProj;
    uniforms.terrainOffset =
        glm::vec3(static_cast<float>(terrain.config().origin.x - camera.worldPosition.x),
                  static_cast<float>(terrain.config().origin.y - camera.worldPosition.y),
                  static_cast<float>(terrain.config().origin.z - camera.worldPosition.z));
    for (int i = 0; i < 4; ++i) {
        const auto index = static_cast<std::size_t>(i);
        uniforms.tiling[static_cast<glm::length_t>(index)] =
            terrain.layers().size() > index ? std::max(terrain.layers()[index].tiling, 0.0001f)
                                            : 0.05f;
    }
    m_uniforms->upload(0, sizeof(uniforms), &uniforms);
    cmd.bindPipeline(m_pipeline.get());
    cmd.bindUniformBuffer(0, m_uniforms.get());
    for (std::uint32_t i = 0; i < 4; ++i) {
        cmd.bindTexture(i, albedoTextures[i] != nullptr ? albedoTextures[i] : m_white.get(),
                        m_sampler.get());
    }
    // The content hash walks every height and splat sample, so it is taken once
    // per render, not once per patch: per patch it cost about 1.3 MB of hashing
    // each at 257x257 and 336 MB each at 4097x4097, before any cache hit.
    const std::uint64_t hash = terrain.stateHash();
    ++m_stats.contentHashes;
    if (hash != m_terrainHash) {
        m_cache.clear();
        m_terrainHash = hash;
    }
    for (const world::TerrainPatch& patch : patches) {
        PatchBuffers* buffers = ensurePatch(terrain, lod, patch);
        if (buffers == nullptr) {
            continue;
        }
        cmd.bindVertexBuffer(0, buffers->vertices.get());
        cmd.bindIndexBuffer(buffers->indices.get());
        cmd.drawIndexed(buffers->indexCount);
        ++m_stats.drawCalls;
        m_stats.triangles += buffers->indexCount / 3;
    }
    m_stats.patches = static_cast<std::uint32_t>(patches.size());
}

} // namespace ge::render
