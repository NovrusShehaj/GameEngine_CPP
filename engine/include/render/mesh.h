// engine/include/render/mesh.h
// M3-03 & M3-08 Mesh, Vertex, SubMesh, AABB, MikkTSpace tangents, and LOD chain.
#pragma once

#include "rhi/rhi_device.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace ge::render
{

struct Vertex {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec4 tangent{1.0f, 0.0f, 0.0f, 1.0f}; // xyz = tangent, w = handedness (+1 or -1)
    glm::vec2 uv0{0.0f};

    static rhi::VertexLayoutDesc layout();
};

struct AABB {
    glm::vec3 min{std::numeric_limits<float>::max()};
    glm::vec3 max{std::numeric_limits<float>::lowest()};

    bool valid() const noexcept
    {
        return min.x <= max.x && min.y <= max.y && min.z <= max.z;
    }

    void expand(const glm::vec3& p) noexcept
    {
        min = glm::min(min, p);
        max = glm::max(max, p);
    }

    void expand(const AABB& box) noexcept
    {
        if (box.valid()) {
            min = glm::min(min, box.min);
            max = glm::max(max, box.max);
        }
    }

    glm::vec3 center() const noexcept
    {
        return valid() ? (min + max) * 0.5f : glm::vec3(0.0f);
    }

    glm::vec3 extents() const noexcept
    {
        return valid() ? (max - min) * 0.5f : glm::vec3(0.0f);
    }

    float boundingRadius() const noexcept
    {
        return glm::length(extents());
    }

    AABB transformed(const glm::mat4& m) const noexcept;
};

struct SubMesh {
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    std::int32_t baseVertex = 0;
    std::uint32_t materialIndex = 0;
    AABB localBounds{};
};

struct MeshLodData {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<SubMesh> subMeshes;
    float maxDistance = 0.0f; // 0 for LOD0; distance threshold where next LOD takes over
};

struct MeshLodGpu {
    std::shared_ptr<rhi::IBuffer> vertexBuffer;
    std::shared_ptr<rhi::IBuffer> indexBuffer;
    std::vector<SubMesh> subMeshes;
    std::uint32_t vertexCount = 0;
    std::uint32_t indexCount = 0;
    float minDistance = 0.0f;
};

class Mesh
{
public:
    Mesh(rhi::IDevice& device, const std::vector<MeshLodData>& lodChain,
         std::string debugName = "Mesh");

    Mesh(rhi::IDevice& device, const std::vector<Vertex>& vertices,
         const std::vector<std::uint32_t>& indices, std::vector<SubMesh> subMeshes = {},
         std::string debugName = "Mesh", bool generateAutoLods = false);

    const std::string& debugName() const noexcept
    {
        return m_debugName;
    }

    const AABB& localBounds() const noexcept
    {
        return m_bounds;
    }

    float boundingRadius() const noexcept
    {
        return m_bounds.boundingRadius();
    }

    std::size_t lodCount() const noexcept
    {
        return m_lods.size();
    }

    const MeshLodGpu& lod(std::size_t index) const noexcept
    {
        return m_lods[std::min(index, m_lods.size() - 1)];
    }

    // Selects LOD index [0 .. lodCount-1] from camera distance and world scale.
    std::uint32_t selectLod(float distanceToCamera, float worldRadius) const noexcept;

    std::uint64_t meshId() const noexcept
    {
        return m_meshId;
    }

private:
    std::uint64_t m_meshId = 0;
    std::string m_debugName;
    AABB m_bounds{};
    std::vector<MeshLodGpu> m_lods;
};

namespace MeshBuilder
{

void computeSmoothNormals(std::vector<Vertex>& vertices, const std::vector<std::uint32_t>& indices);

// Generates tangent frames using MikkTSpace (M3-03).
void computeMikkTSpaceTangents(std::vector<Vertex>& vertices,
                               const std::vector<std::uint32_t>& indices);

// Spatial vertex-clustering mesh simplifier producing lower-triangle LODs while
// preserving SubMesh boundaries and recomputing normals/tangents.
MeshLodData simplifyLod(const MeshLodData& baseLod, std::uint32_t gridResolution,
                        float minSwitchDistance);

// Procedural PBR-ready primitives (normals + UVs + MikkTSpace tangents).
std::shared_ptr<Mesh> createCube(rhi::IDevice& device, float halfExtent = 0.5f,
                                 bool generateLods = false);
std::shared_ptr<Mesh> createSphere(rhi::IDevice& device, float radius = 0.5f,
                                   std::uint32_t slices = 32, std::uint32_t stacks = 16,
                                   bool generateLods = true);
std::shared_ptr<Mesh> createPlane(rhi::IDevice& device, float halfSizeX = 10.0f,
                                  float halfSizeZ = 10.0f, float uvScale = 1.0f);
std::shared_ptr<Mesh> createQuad(rhi::IDevice& device, float halfExtent = 0.5f);

} // namespace MeshBuilder

} // namespace ge::render
