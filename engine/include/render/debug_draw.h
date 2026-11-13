// engine/include/render/debug_draw.h
// M3-09 Immediate-mode 3D & 2D Debug Draw:
//  - World-space lines, wire AABBs, wire spheres, frustums/cones, coordinate axes, grids
//  - Embedded 8x8 bitmap font rendering for 3D world-projected labels and 2D screen text
//  - Batched into a single persistent-mapped dynamic vertex buffer draw per frame
#pragma once

#include "render/mesh.h"
#include "render/shader_system.h"
#include "rhi/rhi_device.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace ge::render
{

class DebugDraw
{
public:
    DebugDraw(rhi::IDevice& device, ShaderSystem& shaders, std::size_t maxVertices = 131072);

    void clear();

    // Camera-relative 3D primitives (caller passes camera-relative coordinates or
    // uses `setCameraOrigin` so world double coordinates convert automatically).
    void setCameraOrigin(const glm::dvec3& cameraWorldOrigin) noexcept
    {
        m_cameraOrigin = cameraWorldOrigin;
    }

    void addLine(const glm::dvec3& worldA, const glm::dvec3& worldB, const glm::vec4& color);
    void addAABB(const AABB& worldBox, const glm::vec4& color);
    void addSphere(const glm::dvec3& worldCenter, float radius, const glm::vec4& color,
                   std::uint32_t segments = 16);
    void addAxes(const glm::dvec3& worldOrigin, float length = 1.0f);
    void addGrid(double yPlane = 0.0, int halfLines = 10, float spacing = 1.0f,
                 const glm::vec4& color = glm::vec4(0.35f, 0.38f, 0.42f, 0.7f));
    void addFrustum(const glm::mat4& invCameraRelViewProj, const glm::vec4& color);

    // 3D world-anchored text label and 2D pixel-space text (rendered via stroke/glyph segments
    // + embedded 8x8 glyph quads so zero external font files are needed).
    void addText3D(const glm::dvec3& worldPos, std::string_view text, const glm::vec4& color,
                   float pixelScale = 1.5f);
    void addText2D(float pixelX, float pixelY, std::string_view text, const glm::vec4& color,
                   float scale = 1.5f);

    std::size_t lineVertexCount() const noexcept
    {
        return m_lineVerts.size();
    }
    std::size_t textVertexCount() const noexcept
    {
        return m_textVerts.size();
    }
    bool empty() const noexcept
    {
        return m_lineVerts.empty() && m_pending3dLabels.empty() && m_textVerts.empty();
    }

    void flush(rhi::ICommandList& cmd, const glm::mat4& cameraRelViewProj,
               std::uint32_t viewportWidth, std::uint32_t viewportHeight);

private:
    struct DebugLineVert {
        glm::vec3 pos;
        glm::vec4 color;
    };

    struct DebugTextVert {
        glm::vec2 screenPos;
        glm::vec2 uv;
        glm::vec4 color;
    };

    struct Pending3dLabel {
        glm::vec3 camRelPos;
        std::string text;
        glm::vec4 color;
        float scale = 1.5f;
    };

    void appendGlyphQuads(float startX, float startY, std::string_view text, const glm::vec4& color,
                          float scale);

    rhi::IDevice& m_device;
    std::size_t m_maxVertices = 0;
    glm::dvec3 m_cameraOrigin{0.0};

    std::vector<DebugLineVert> m_lineVerts;
    std::vector<DebugTextVert> m_textVerts;
    std::vector<Pending3dLabel> m_pending3dLabels;

    std::shared_ptr<rhi::IBuffer> m_lineVbo;
    std::shared_ptr<rhi::IBuffer> m_textVbo;
    std::shared_ptr<rhi::ITexture> m_fontAtlas;
    std::shared_ptr<rhi::ISampler> m_fontSampler;

    std::shared_ptr<ShaderVariant> m_lineShader;
    std::shared_ptr<rhi::IPipeline> m_linePipe;
    std::shared_ptr<ShaderVariant> m_textShader;
    std::shared_ptr<rhi::IPipeline> m_textPipe;
};

} // namespace ge::render
