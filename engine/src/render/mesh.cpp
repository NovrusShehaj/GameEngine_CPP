// engine/src/render/mesh.cpp
// M3-03 Mesh, MikkTSpace tangent generation, spatial LOD simplification, and
// procedural PBR geometry.
#include "render/mesh.h"

#include <mikktspace.h>

#include <atomic>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace ge::render
{

namespace
{
std::atomic<std::uint64_t> g_nextMeshId{1};
} // namespace

rhi::VertexLayoutDesc Vertex::layout()
{
    rhi::VertexLayoutDesc desc;
    desc.bindings.push_back(rhi::VertexBinding{0, sizeof(Vertex), false});
    desc.attributes = {
        rhi::VertexAttribute{0, 0, rhi::VertexFormat::Float3,
                             static_cast<std::uint32_t>(offsetof(Vertex, position))},
        rhi::VertexAttribute{1, 0, rhi::VertexFormat::Float3,
                             static_cast<std::uint32_t>(offsetof(Vertex, normal))},
        rhi::VertexAttribute{2, 0, rhi::VertexFormat::Float4,
                             static_cast<std::uint32_t>(offsetof(Vertex, tangent))},
        rhi::VertexAttribute{3, 0, rhi::VertexFormat::Float2,
                             static_cast<std::uint32_t>(offsetof(Vertex, uv0))},
    };
    return desc;
}

AABB AABB::transformed(const glm::mat4& m) const noexcept
{
    if (!valid()) {
        return {};
    }
    const glm::vec3 c = center();
    const glm::vec3 e = extents();
    const glm::vec3 worldCenter = glm::vec3(m * glm::vec4(c, 1.0f));
    glm::vec3 worldExtents(0.0f);
    for (int col = 0; col < 3; ++col) {
        for (int row = 0; row < 3; ++row) {
            worldExtents[row] += std::abs(m[col][row]) * e[col];
        }
    }
    AABB out;
    out.min = worldCenter - worldExtents;
    out.max = worldCenter + worldExtents;
    return out;
}

Mesh::Mesh(rhi::IDevice& device, const std::vector<MeshLodData>& lodChain, std::string debugName)
    : m_meshId(g_nextMeshId.fetch_add(1, std::memory_order_relaxed)),
      m_debugName(std::move(debugName))
{
    if (lodChain.empty() || lodChain[0].vertices.empty() || lodChain[0].indices.empty()) {
        throw std::runtime_error("Mesh: LOD0 must have non-empty vertices and indices");
    }

    for (const Vertex& v : lodChain[0].vertices) {
        m_bounds.expand(v.position);
    }

    m_lods.reserve(lodChain.size());
    for (std::size_t i = 0; i < lodChain.size(); ++i) {
        const MeshLodData& src = lodChain[i];
        if (src.vertices.empty() || src.indices.empty()) {
            continue;
        }
        MeshLodGpu gpu;
        rhi::BufferDesc vbDesc;
        vbDesc.size = src.vertices.size() * sizeof(Vertex);
        vbDesc.usage = rhi::BufferUsage::Vertex;
        vbDesc.memoryAccess = rhi::MemoryAccess::GpuOnly;
        vbDesc.debugName = m_debugName + ":VB_LOD" + std::to_string(i);
        gpu.vertexBuffer = device.createBuffer(vbDesc, src.vertices.data());

        rhi::BufferDesc ibDesc;
        ibDesc.size = src.indices.size() * sizeof(std::uint32_t);
        ibDesc.usage = rhi::BufferUsage::Index;
        ibDesc.memoryAccess = rhi::MemoryAccess::GpuOnly;
        ibDesc.debugName = m_debugName + ":IB_LOD" + std::to_string(i);
        gpu.indexBuffer = device.createBuffer(ibDesc, src.indices.data());

        gpu.vertexCount = static_cast<std::uint32_t>(src.vertices.size());
        gpu.indexCount = static_cast<std::uint32_t>(src.indices.size());
        gpu.minDistance = src.maxDistance;

        if (src.subMeshes.empty()) {
            SubMesh single;
            single.firstIndex = 0;
            single.indexCount = gpu.indexCount;
            single.baseVertex = 0;
            single.materialIndex = 0;
            single.localBounds = m_bounds;
            gpu.subMeshes.push_back(single);
        } else {
            gpu.subMeshes = src.subMeshes;
            for (SubMesh& sm : gpu.subMeshes) {
                if (!sm.localBounds.valid()) {
                    sm.localBounds = m_bounds;
                }
            }
        }
        m_lods.push_back(std::move(gpu));
    }
}

Mesh::Mesh(rhi::IDevice& device, const std::vector<Vertex>& vertices,
           const std::vector<std::uint32_t>& indices, std::vector<SubMesh> subMeshes,
           std::string debugName, bool generateAutoLods)
    : m_meshId(0)
{
    MeshLodData lod0;
    lod0.vertices = vertices;
    lod0.indices = indices;
    lod0.subMeshes = std::move(subMeshes);
    lod0.maxDistance = 0.0f;

    std::vector<MeshLodData> chain;
    chain.push_back(std::move(lod0));

    if (generateAutoLods && indices.size() >= 72) {
        AABB tmpBounds;
        for (const auto& v : vertices) {
            tmpBounds.expand(v.position);
        }
        const float r = std::max(0.5f, tmpBounds.boundingRadius());
        MeshLodData lod1 = MeshBuilder::simplifyLod(chain[0], 10, r * 18.0f);
        if (lod1.indices.size() >= 12 && lod1.indices.size() < chain[0].indices.size()) {
            chain.push_back(std::move(lod1));
        }
        MeshLodData lod2 = MeshBuilder::simplifyLod(chain[0], 5, r * 40.0f);
        if (lod2.indices.size() >= 12 && lod2.indices.size() < chain.back().indices.size()) {
            chain.push_back(std::move(lod2));
        }
    }

    Mesh built(device, chain, std::move(debugName));
    m_meshId = built.m_meshId;
    m_debugName = std::move(built.m_debugName);
    m_bounds = built.m_bounds;
    m_lods = std::move(built.m_lods);
}

std::uint32_t Mesh::selectLod(float distanceToCamera, float worldRadius) const noexcept
{
    if (m_lods.size() <= 1) {
        return 0;
    }
    const float localR = std::max(1e-3f, m_bounds.boundingRadius());
    const float scaleFactor = std::max(0.1f, worldRadius / localR);
    std::uint32_t chosen = 0;
    for (std::size_t i = 1; i < m_lods.size(); ++i) {
        const float threshold = m_lods[i].minDistance * scaleFactor;
        if (distanceToCamera >= threshold) {
            chosen = static_cast<std::uint32_t>(i);
        }
    }
    return chosen;
}

// ---------------------------------------------------------------------------
// MeshBuilder — Smooth normals, MikkTSpace tangents, LOD simplification
// ---------------------------------------------------------------------------
namespace MeshBuilder
{

void computeSmoothNormals(std::vector<Vertex>& vertices, const std::vector<std::uint32_t>& indices)
{
    for (Vertex& v : vertices) {
        v.normal = glm::vec3(0.0f);
    }
    for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
        const std::uint32_t i0 = indices[i];
        const std::uint32_t i1 = indices[i + 1];
        const std::uint32_t i2 = indices[i + 2];
        if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size()) {
            continue;
        }
        const glm::vec3 e1 = vertices[i1].position - vertices[i0].position;
        const glm::vec3 e2 = vertices[i2].position - vertices[i0].position;
        const glm::vec3 areaNormal = glm::cross(e1, e2);
        vertices[i0].normal += areaNormal;
        vertices[i1].normal += areaNormal;
        vertices[i2].normal += areaNormal;
    }
    for (Vertex& v : vertices) {
        const float len = glm::length(v.normal);
        v.normal = (len > 1e-8f) ? (v.normal / len) : glm::vec3(0.0f, 1.0f, 0.0f);
    }
}

namespace
{

struct MikkContextData {
    std::vector<Vertex> unindexedVertices;
    const std::vector<Vertex>* srcVertices = nullptr;
    const std::vector<std::uint32_t>* srcIndices = nullptr;
};

int mikkGetNumFaces(const SMikkTSpaceContext* pContext)
{
    const auto* data = static_cast<const MikkContextData*>(pContext->m_pUserData);
    return static_cast<int>(data->srcIndices->size() / 3u);
}

int mikkGetNumVerticesOfFace(const SMikkTSpaceContext* /*pContext*/, const int /*iFace*/)
{
    return 3;
}

void mikkGetPosition(const SMikkTSpaceContext* pContext, float fvPosOut[], const int iFace,
                     const int iVert)
{
    const auto* data = static_cast<const MikkContextData*>(pContext->m_pUserData);
    const std::uint32_t idx =
        (*data->srcIndices)[static_cast<std::size_t>(iFace) * 3u + static_cast<std::size_t>(iVert)];
    const glm::vec3& p = (*data->srcVertices)[idx].position;
    fvPosOut[0] = p.x;
    fvPosOut[1] = p.y;
    fvPosOut[2] = p.z;
}

void mikkGetNormal(const SMikkTSpaceContext* pContext, float fvNormOut[], const int iFace,
                   const int iVert)
{
    const auto* data = static_cast<const MikkContextData*>(pContext->m_pUserData);
    const std::uint32_t idx =
        (*data->srcIndices)[static_cast<std::size_t>(iFace) * 3u + static_cast<std::size_t>(iVert)];
    const glm::vec3& n = (*data->srcVertices)[idx].normal;
    fvNormOut[0] = n.x;
    fvNormOut[1] = n.y;
    fvNormOut[2] = n.z;
}

void mikkGetTexCoord(const SMikkTSpaceContext* pContext, float fvTexcOut[], const int iFace,
                     const int iVert)
{
    const auto* data = static_cast<const MikkContextData*>(pContext->m_pUserData);
    const std::uint32_t idx =
        (*data->srcIndices)[static_cast<std::size_t>(iFace) * 3u + static_cast<std::size_t>(iVert)];
    const glm::vec2& uv = (*data->srcVertices)[idx].uv0;
    fvTexcOut[0] = uv.x;
    fvTexcOut[1] = uv.y;
}

void mikkSetTSpaceBasic(const SMikkTSpaceContext* pContext, const float fvTangent[],
                        const float fSign, const int iFace, const int iVert)
{
    auto* data = static_cast<MikkContextData*>(pContext->m_pUserData);
    const std::size_t corner =
        static_cast<std::size_t>(iFace) * 3u + static_cast<std::size_t>(iVert);
    data->unindexedVertices[corner].tangent =
        glm::vec4(fvTangent[0], fvTangent[1], fvTangent[2], fSign);
}

} // namespace

void computeMikkTSpaceTangents(std::vector<Vertex>& vertices,
                               const std::vector<std::uint32_t>& indices)
{
    if (vertices.empty() || indices.size() < 3) {
        return;
    }

    MikkContextData userData;
    userData.srcVertices = &vertices;
    userData.srcIndices = &indices;
    userData.unindexedVertices.resize(indices.size());
    for (std::size_t i = 0; i < indices.size(); ++i) {
        userData.unindexedVertices[i] = vertices[indices[i]];
    }

    SMikkTSpaceInterface iface{};
    iface.m_getNumFaces = mikkGetNumFaces;
    iface.m_getNumVerticesOfFace = mikkGetNumVerticesOfFace;
    iface.m_getPosition = mikkGetPosition;
    iface.m_getNormal = mikkGetNormal;
    iface.m_getTexCoord = mikkGetTexCoord;
    iface.m_setTSpaceBasic = mikkSetTSpaceBasic;

    SMikkTSpaceContext ctx{};
    ctx.m_pInterface = &iface;
    ctx.m_pUserData = &userData;

    if (genTangSpaceDefault(&ctx) == 0) {
        return;
    }

    // Average MikkTSpace tangents back onto the indexed vertex buffer while
    // re-orthogonalizing against each vertex normal (Gram-Schmidt).
    std::vector<glm::vec3> accumTan(vertices.size(), glm::vec3(0.0f));
    std::vector<float> accumSign(vertices.size(), 0.0f);
    for (std::size_t i = 0; i < indices.size(); ++i) {
        const std::uint32_t vIdx = indices[i];
        const glm::vec4& t = userData.unindexedVertices[i].tangent;
        accumTan[vIdx] += glm::vec3(t.x, t.y, t.z);
        accumSign[vIdx] += t.w;
    }

    for (std::size_t vIdx = 0; vIdx < vertices.size(); ++vIdx) {
        const glm::vec3 n = glm::normalize(vertices[vIdx].normal);
        glm::vec3 t = accumTan[vIdx] - n * glm::dot(n, accumTan[vIdx]);
        const float len = glm::length(t);
        if (len > 1e-6f) {
            t /= len;
        } else {
            const glm::vec3 axis =
                std::abs(n.y) < 0.99f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
            t = glm::normalize(glm::cross(axis, n));
        }
        const float sign = (accumSign[vIdx] < 0.0f) ? -1.0f : 1.0f;
        vertices[vIdx].tangent = glm::vec4(t, sign);
    }
}

MeshLodData simplifyLod(const MeshLodData& baseLod, std::uint32_t gridResolution,
                        float minSwitchDistance)
{
    MeshLodData out;
    out.maxDistance = minSwitchDistance;
    if (baseLod.vertices.empty() || baseLod.indices.size() < 3 || gridResolution < 2) {
        return out;
    }

    AABB box;
    for (const Vertex& v : baseLod.vertices) {
        box.expand(v.position);
    }
    const glm::vec3 span = glm::max(box.max - box.min, glm::vec3(1e-4f));
    const float resF = static_cast<float>(gridResolution);

    struct CellAccum {
        glm::vec3 posSum{0.0f};
        glm::vec3 normSum{0.0f};
        glm::vec2 uvSum{0.0f};
        std::uint32_t count = 0;
        std::uint32_t newIndex = 0;
    };

    std::unordered_map<std::uint64_t, CellAccum> cells;
    std::vector<std::uint64_t> vertexCellKeys(baseLod.vertices.size());

    for (std::size_t i = 0; i < baseLod.vertices.size(); ++i) {
        const Vertex& v = baseLod.vertices[i];
        const glm::vec3 rel = (v.position - box.min) / span;
        const auto gx = static_cast<std::uint64_t>(
            std::clamp(static_cast<int>(rel.x * resF), 0, static_cast<int>(gridResolution) - 1));
        const auto gy = static_cast<std::uint64_t>(
            std::clamp(static_cast<int>(rel.y * resF), 0, static_cast<int>(gridResolution) - 1));
        const auto gz = static_cast<std::uint64_t>(
            std::clamp(static_cast<int>(rel.z * resF), 0, static_cast<int>(gridResolution) - 1));
        const std::uint64_t key = (gx << 40u) | (gy << 20u) | gz;
        vertexCellKeys[i] = key;

        CellAccum& acc = cells[key];
        acc.posSum += v.position;
        acc.normSum += v.normal;
        acc.uvSum += v.uv0;
        ++acc.count;
    }

    out.vertices.reserve(cells.size());
    for (auto& [key, acc] : cells) {
        acc.newIndex = static_cast<std::uint32_t>(out.vertices.size());
        const float inv = 1.0f / static_cast<float>(acc.count);
        Vertex v;
        v.position = acc.posSum * inv;
        const float nLen = glm::length(acc.normSum);
        v.normal = (nLen > 1e-6f) ? (acc.normSum / nLen) : glm::vec3(0.0f, 1.0f, 0.0f);
        v.uv0 = acc.uvSum * inv;
        out.vertices.push_back(v);
    }

    std::vector<SubMesh> srcSubMeshes = baseLod.subMeshes;
    if (srcSubMeshes.empty()) {
        SubMesh whole;
        whole.firstIndex = 0;
        whole.indexCount = static_cast<std::uint32_t>(baseLod.indices.size());
        whole.materialIndex = 0;
        whole.localBounds = box;
        srcSubMeshes.push_back(whole);
    }

    for (const SubMesh& sm : srcSubMeshes) {
        SubMesh dstSm;
        dstSm.firstIndex = static_cast<std::uint32_t>(out.indices.size());
        dstSm.materialIndex = sm.materialIndex;

        const std::size_t endIdx =
            std::min<std::size_t>(baseLod.indices.size(), sm.firstIndex + sm.indexCount);
        for (std::size_t i = sm.firstIndex; i + 2 < endIdx; i += 3) {
            const std::uint32_t a = cells[vertexCellKeys[baseLod.indices[i]]].newIndex;
            const std::uint32_t b = cells[vertexCellKeys[baseLod.indices[i + 1]]].newIndex;
            const std::uint32_t c = cells[vertexCellKeys[baseLod.indices[i + 2]]].newIndex;
            if (a == b || b == c || a == c) {
                continue; // collapsed triangle
            }
            out.indices.push_back(a);
            out.indices.push_back(b);
            out.indices.push_back(c);
            dstSm.localBounds.expand(out.vertices[a].position);
            dstSm.localBounds.expand(out.vertices[b].position);
            dstSm.localBounds.expand(out.vertices[c].position);
        }
        dstSm.indexCount = static_cast<std::uint32_t>(out.indices.size()) - dstSm.firstIndex;
        if (dstSm.indexCount > 0) {
            out.subMeshes.push_back(dstSm);
        }
    }

    if (!out.indices.empty()) {
        computeMikkTSpaceTangents(out.vertices, out.indices);
    }
    return out;
}

std::shared_ptr<Mesh> createCube(rhi::IDevice& device, float h, bool generateLods)
{
    struct Face {
        glm::vec3 n;
        glm::vec3 u;
        glm::vec3 v;
    };
    const Face faces[6] = {
        {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}},   // +Z
        {{0, 0, -1}, {-1, 0, 0}, {0, 1, 0}}, // -Z
        {{1, 0, 0}, {0, 0, -1}, {0, 1, 0}},  // +X
        {{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}},  // -X
        {{0, 1, 0}, {1, 0, 0}, {0, 0, -1}},  // +Y
        {{0, -1, 0}, {1, 0, 0}, {0, 0, 1}},  // -Y
    };

    std::vector<Vertex> verts;
    std::vector<std::uint32_t> indices;
    verts.reserve(24);
    indices.reserve(36);

    for (const Face& f : faces) {
        const auto base = static_cast<std::uint32_t>(verts.size());
        const glm::vec2 uvs[4] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
        const glm::vec2 signs[4] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
        for (int c = 0; c < 4; ++c) {
            Vertex v;
            v.position = (f.n + f.u * signs[c].x + f.v * signs[c].y) * h;
            v.normal = f.n;
            v.uv0 = uvs[c];
            verts.push_back(v);
        }
        indices.insert(indices.end(), {base + 0, base + 1, base + 2, base + 0, base + 2, base + 3});
    }

    computeMikkTSpaceTangents(verts, indices);
    return std::make_shared<Mesh>(device, verts, indices, std::vector<SubMesh>{}, "Primitive:Cube",
                                  generateLods);
}

std::shared_ptr<Mesh> createSphere(rhi::IDevice& device, float radius, std::uint32_t slices,
                                   std::uint32_t stacks, bool generateLods)
{
    slices = std::max(8u, slices);
    stacks = std::max(6u, stacks);

    auto buildSphereLod = [radius](std::uint32_t sl, std::uint32_t st, float minDist) {
        MeshLodData lod;
        lod.maxDistance = minDist;
        const float pi = std::numbers::pi_v<float>;
        for (std::uint32_t y = 0; y <= st; ++y) {
            const float vCoord = static_cast<float>(y) / static_cast<float>(st);
            const float phi = vCoord * pi;
            for (std::uint32_t x = 0; x <= sl; ++x) {
                const float uCoord = static_cast<float>(x) / static_cast<float>(sl);
                const float theta = uCoord * 2.0f * pi;
                const glm::vec3 dir(std::sin(phi) * std::cos(theta), std::cos(phi),
                                    std::sin(phi) * std::sin(theta));
                Vertex v;
                v.position = dir * radius;
                v.normal = dir;
                v.uv0 = glm::vec2(uCoord, 1.0f - vCoord);
                lod.vertices.push_back(v);
            }
        }
        const std::uint32_t ring = sl + 1;
        for (std::uint32_t y = 0; y < st; ++y) {
            for (std::uint32_t x = 0; x < sl; ++x) {
                const std::uint32_t i0 = y * ring + x;
                const std::uint32_t i1 = (y + 1) * ring + x;
                const std::uint32_t i2 = (y + 1) * ring + (x + 1);
                const std::uint32_t i3 = y * ring + (x + 1);
                lod.indices.insert(lod.indices.end(), {i0, i2, i1, i0, i3, i2});
            }
        }
        computeMikkTSpaceTangents(lod.vertices, lod.indices);
        return lod;
    };

    std::vector<MeshLodData> chain;
    chain.push_back(buildSphereLod(slices, stacks, 0.0f));
    if (generateLods) {
        chain.push_back(
            buildSphereLod(std::max(8u, slices / 2), std::max(6u, stacks / 2), radius * 55.0f));
        chain.push_back(
            buildSphereLod(std::max(6u, slices / 4), std::max(4u, stacks / 3), radius * 130.0f));
    }
    return std::make_shared<Mesh>(device, chain, "Primitive:Sphere");
}

std::shared_ptr<Mesh> createPlane(rhi::IDevice& device, float halfSizeX, float halfSizeZ,
                                  float uvScale)
{
    std::vector<Vertex> verts = {
        {{-halfSizeX, 0.0f, halfSizeZ}, {0, 1, 0}, {1, 0, 0, 1}, {0.0f, 0.0f}},
        {{halfSizeX, 0.0f, halfSizeZ}, {0, 1, 0}, {1, 0, 0, 1}, {uvScale, 0.0f}},
        {{halfSizeX, 0.0f, -halfSizeZ}, {0, 1, 0}, {1, 0, 0, 1}, {uvScale, uvScale}},
        {{-halfSizeX, 0.0f, -halfSizeZ}, {0, 1, 0}, {1, 0, 0, 1}, {0.0f, uvScale}},
    };
    const std::vector<std::uint32_t> indices = {0, 1, 2, 0, 2, 3};
    computeMikkTSpaceTangents(verts, indices);
    return std::make_shared<Mesh>(device, verts, indices, std::vector<SubMesh>{},
                                  "Primitive:Plane");
}

std::shared_ptr<Mesh> createQuad(rhi::IDevice& device, float halfExtent)
{
    std::vector<Vertex> verts = {
        {{-halfExtent, -halfExtent, 0.0f}, {0, 0, 1}, {1, 0, 0, 1}, {0.0f, 0.0f}},
        {{halfExtent, -halfExtent, 0.0f}, {0, 0, 1}, {1, 0, 0, 1}, {1.0f, 0.0f}},
        {{halfExtent, halfExtent, 0.0f}, {0, 0, 1}, {1, 0, 0, 1}, {1.0f, 1.0f}},
        {{-halfExtent, halfExtent, 0.0f}, {0, 0, 1}, {1, 0, 0, 1}, {0.0f, 1.0f}},
    };
    const std::vector<std::uint32_t> indices = {0, 1, 2, 0, 2, 3};
    computeMikkTSpaceTangents(verts, indices);
    return std::make_shared<Mesh>(device, verts, indices, std::vector<SubMesh>{}, "Primitive:Quad");
}

} // namespace MeshBuilder

} // namespace ge::render
