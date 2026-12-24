// engine/src/ui/rmlui_render_interface.cpp
// RmlUi RenderInterface over the engine RHI (M5-07).
//
// RmlUi hands geometry as vertex/index arrays in its own format; this class
// uploads them into RHI buffers and issues draws through the engine's command
// list. No GL call appears here, so the UI works on any RHI backend (D-03).
//
// Textures are loaded through RmlUi's own loader into RGBA8 and uploaded as RHI
// textures. Fonts are handled by RmlUi's FreeType engine, which generates its
// own texture atlases through GenerateTexture().
#include "ui/rmlui_render_interface.h"

#include "core/log.h"
#include "render/shader_system.h"

#include <RmlUi/Core/Core.h>
#include <RmlUi/Core/RenderInterface.h>
#include <RmlUi/Core/Vertex.h>

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace ge::ui
{
namespace
{

// The UI shader: position in pixels, UV, colour, sampled from an RGBA8 atlas.
// RmlUi's colours and generated textures are premultiplied by alpha.
const char* kUiVertGlsl = R"(#version 460 core
layout(location = 0) in vec2 aPosition;
layout(location = 1) in vec2 aUv;
layout(location = 2) in vec4 aColor;

uniform vec2 uViewportSize;
// The per-draw offset RmlUi passes to RenderGeometry, in pixels.
uniform vec2 uTranslation;

out vec2 vUv;
out vec4 vColor;

void main() {
    // RmlUi works in pixels with the origin at the top-left; clip space has the
    // origin at the centre and +Y up, so flip Y and map to [-1, 1].
    vec2 position = aPosition + uTranslation;
    vec2 ndc = vec2(position.x / uViewportSize.x * 2.0 - 1.0,
                    1.0 - position.y / uViewportSize.y * 2.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
    vUv = aUv;
    vColor = aColor;
}
)";

const char* kUiFragGlsl = R"(#version 460 core
in vec2 vUv;
in vec4 vColor;

uniform sampler2D uTexture;

out vec4 fragColor;

void main() {
    fragColor = texture(uTexture, vUv) * vColor;
}
)";

} // namespace

// ---------------------------------------------------------------------------
// Compiled geometry
// ---------------------------------------------------------------------------
struct RmlRenderInterface::CompiledGeometry {
    std::shared_ptr<rhi::IBuffer> vertexBuffer;
    std::shared_ptr<rhi::IBuffer> indexBuffer;
    std::uint32_t indexCount = 0;
};

struct RmlRenderInterface::LoadedTexture {
    std::shared_ptr<rhi::ITexture> texture;
    std::shared_ptr<rhi::ISampler> sampler;
};

RmlRenderInterface::RmlRenderInterface(rhi::IDevice& device, render::ShaderSystem& shaders)
    : m_device(&device), m_shaders(&shaders)
{
    // A 1x1 white texture so geometry with no texture still samples something
    // valid rather than reading whatever was bound last.
    const std::uint8_t white[4] = {255, 255, 255, 255};
    rhi::TextureDesc desc;
    desc.width = 1;
    desc.height = 1;
    desc.format = rhi::TextureFormat::RGBA8_UNORM;
    desc.debugName = "RmlUi:White";
    m_whiteTexture = m_device->createTexture(desc, white, sizeof(white));
    rhi::SamplerDesc samplerDesc;
    samplerDesc.minFilter = rhi::FilterMode::Nearest;
    samplerDesc.magFilter = rhi::FilterMode::Nearest;
    m_whiteSampler = m_device->createSampler(samplerDesc);

    std::shared_ptr<render::ShaderVariant> shader =
        m_shaders->compileGraphicsFromSource("RmlUi:Ui", kUiVertGlsl, kUiFragGlsl);
    if (shader) {
        rhi::GraphicsPipelineDesc pipelineDesc;
        pipelineDesc.shader = shader->sharedProgram();
        pipelineDesc.debugName = "RmlUi:Ui";
        pipelineDesc.topology = rhi::PrimitiveTopology::Triangles;
        // Rml::Vertex: position, premultiplied RGBA8 colour, texture coordinate.
        // Without this layout the GL backend enables no attributes and every
        // vertex reads the same default values, so nothing is drawn.
        pipelineDesc.vertexLayout.bindings = {{0, sizeof(Rml::Vertex), false}};
        pipelineDesc.vertexLayout.attributes = {
            {0, 0, rhi::VertexFormat::Float2,
             static_cast<std::uint32_t>(offsetof(Rml::Vertex, position))},
            {1, 0, rhi::VertexFormat::Float2,
             static_cast<std::uint32_t>(offsetof(Rml::Vertex, tex_coord))},
            {2, 0, rhi::VertexFormat::UByte4Norm,
             static_cast<std::uint32_t>(offsetof(Rml::Vertex, colour))},
        };
        pipelineDesc.raster.cullMode = rhi::CullMode::None;
        pipelineDesc.depthStencil.depthTestEnable = false;
        pipelineDesc.depthStencil.depthWriteEnable = false;
        pipelineDesc.blend.blendEnable = true;
        // Premultiplied alpha, as RmlUi's own GL backend blends.
        pipelineDesc.blend.srcColorFactor = rhi::BlendFactor::One;
        pipelineDesc.blend.dstColorFactor = rhi::BlendFactor::OneMinusSrcAlpha;
        pipelineDesc.blend.srcAlphaFactor = rhi::BlendFactor::One;
        pipelineDesc.blend.dstAlphaFactor = rhi::BlendFactor::OneMinusSrcAlpha;
        m_pipeline = m_device->createGraphicsPipeline(pipelineDesc);
        m_shader = shader;
        m_locViewportSize = shader->uniformLocation("uViewportSize");
        m_locTranslation = shader->uniformLocation("uTranslation");
    }
    if (!m_pipeline) {
        GE_LOG_ERROR("RmlUi: failed to build the UI pipeline");
    }
}

RmlRenderInterface::~RmlRenderInterface() = default;

void RmlRenderInterface::setViewport(std::uint32_t width, std::uint32_t height)
{
    m_viewportWidth = std::max(width, 1u);
    m_viewportHeight = std::max(height, 1u);
}

void RmlRenderInterface::beginFrame(rhi::ICommandList& cmd)
{
    m_commandList = &cmd;
    m_drawCalls = 0;
    m_scissorEnabled = false;
    m_scissor = Rml::Rectanglei::FromPositionSize(
        Rml::Vector2i(0, 0),
        Rml::Vector2i(static_cast<int>(m_viewportWidth), static_cast<int>(m_viewportHeight)));
    if (m_pipeline) {
        cmd.bindPipeline(m_pipeline.get());
        cmd.setUniformVec2(m_locViewportSize, glm::vec2(static_cast<float>(m_viewportWidth),
                                                        static_cast<float>(m_viewportHeight)));
    }
}

void RmlRenderInterface::endFrame()
{
    m_commandList = nullptr;
}

// ---------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------
Rml::CompiledGeometryHandle
RmlRenderInterface::CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                    Rml::Span<const int> indices)
{
    if (vertices.empty() || indices.empty() || m_device == nullptr) {
        return 0;
    }
    auto geometry = std::make_unique<CompiledGeometry>();

    rhi::BufferDesc vertexDesc;
    vertexDesc.size = sizeof(Rml::Vertex) * vertices.size();
    vertexDesc.usage = rhi::BufferUsage::Vertex;
    vertexDesc.memoryAccess = rhi::MemoryAccess::GpuOnly;
    vertexDesc.debugName = "RmlUi:Vertices";
    geometry->vertexBuffer = m_device->createBuffer(vertexDesc, vertices.data());
    if (!geometry->vertexBuffer) {
        return 0;
    }

    // RmlUi indices are 32-bit ints; the RHI takes unsigned.
    std::vector<std::uint32_t> converted(indices.size());
    for (std::size_t i = 0; i < indices.size(); ++i) {
        converted[i] = static_cast<std::uint32_t>(indices[i]);
    }
    rhi::BufferDesc indexDesc;
    indexDesc.size = sizeof(std::uint32_t) * converted.size();
    indexDesc.usage = rhi::BufferUsage::Index;
    indexDesc.memoryAccess = rhi::MemoryAccess::GpuOnly;
    indexDesc.debugName = "RmlUi:Indices";
    geometry->indexBuffer = m_device->createBuffer(indexDesc, converted.data());
    if (!geometry->indexBuffer) {
        return 0;
    }
    geometry->indexCount = static_cast<std::uint32_t>(converted.size());

    const auto handle = reinterpret_cast<Rml::CompiledGeometryHandle>(geometry.release());
    return handle;
}

void RmlRenderInterface::RenderGeometry(Rml::CompiledGeometryHandle geometryHandle,
                                        Rml::Vector2f translation, Rml::TextureHandle textureHandle)
{
    if (m_commandList == nullptr || geometryHandle == 0) {
        return;
    }
    // RmlUi hands geometry and textures back as integer handles; they are
    // the pointers this interface returned when it created them.
    auto* geometry =
        reinterpret_cast<CompiledGeometry*>(geometryHandle); // NOLINT(performance-no-int-to-ptr)

    // Scissor: RmlUi enables it per element. The RHI scissor is in pixels with
    // the origin at the bottom-left, so the RmlUi rect (top-left origin) has to
    // be flipped.
    if (m_scissorEnabled) {
        // RmlUi's rectangle has a top-left origin; the RHI scissor has a
        // bottom-left one, so the Y axis is flipped here.
        const int y = static_cast<int>(m_viewportHeight) - m_scissor.Top() - m_scissor.Height();
        rhi::ScissorRect rect;
        rect.x = std::max(m_scissor.Left(), 0);
        rect.y = std::max(y, 0);
        rect.width = static_cast<std::uint32_t>(std::max(m_scissor.Width(), 0));
        rect.height = static_cast<std::uint32_t>(std::max(m_scissor.Height(), 0));
        m_commandList->setScissor(rect);
    } else {
        rhi::ScissorRect rect;
        rect.x = 0;
        rect.y = 0;
        rect.width = m_viewportWidth;
        rect.height = m_viewportHeight;
        m_commandList->setScissor(rect);
    }

    // Bind the texture (or the white fallback).
    if (textureHandle != 0) {
        auto* texture =
            reinterpret_cast<LoadedTexture*>(textureHandle); // NOLINT(performance-no-int-to-ptr)
        m_commandList->bindTexture(0, texture->texture.get(), texture->sampler.get());
    } else if (m_whiteTexture) {
        m_commandList->bindTexture(0, m_whiteTexture.get(), m_whiteSampler.get());
    }

    // RmlUi's per-draw translation, in pixels. Positioned and scrolled
    // elements reuse one compiled geometry at different offsets.
    m_commandList->setUniformVec2(m_locTranslation, glm::vec2(translation.x, translation.y));

    m_commandList->bindVertexBuffer(0, geometry->vertexBuffer.get(), 0, sizeof(Rml::Vertex));
    m_commandList->bindIndexBuffer(geometry->indexBuffer.get(), rhi::IndexType::UInt32);
    m_commandList->drawIndexed(geometry->indexCount);
    ++m_drawCalls;
}

void RmlRenderInterface::ReleaseGeometry(Rml::CompiledGeometryHandle geometryHandle)
{
    if (geometryHandle == 0) {
        return;
    }
    // NOLINTNEXTLINE(performance-no-int-to-ptr,cppcoreguidelines-owning-memory): RmlUi handle
    delete reinterpret_cast<CompiledGeometry*>(geometryHandle);
}

// ---------------------------------------------------------------------------
// Textures
// ---------------------------------------------------------------------------
Rml::TextureHandle RmlRenderInterface::LoadTexture(Rml::Vector2i& textureDimensions,
                                                   const Rml::String& source)
{
    // File-backed textures are not loaded here: the engine's asset pipeline owns
    // image decoding (D-12), and a UI texture should arrive as a cooked asset
    // rather than as a path RmlUi opens itself. Returning 0 makes RmlUi fall
    // back to a generated texture for that element, which is the correct
    // behaviour for a missing asset.
    (void)textureDimensions;
    (void)source;
    return 0;
}

Rml::TextureHandle RmlRenderInterface::GenerateTexture(Rml::Span<const Rml::byte> source,
                                                       Rml::Vector2i sourceDimensions)
{
    if (m_device == nullptr || sourceDimensions.x <= 0 || sourceDimensions.y <= 0) {
        return 0;
    }
    rhi::TextureDesc desc;
    desc.width = static_cast<std::uint32_t>(sourceDimensions.x);
    desc.height = static_cast<std::uint32_t>(sourceDimensions.y);
    desc.format = rhi::TextureFormat::RGBA8_UNORM;
    desc.debugName = "RmlUi:Generated";
    auto texture = m_device->createTexture(desc, source.data(), source.size());
    if (!texture) {
        return 0;
    }
    rhi::SamplerDesc samplerDesc;
    samplerDesc.minFilter = rhi::FilterMode::Linear;
    samplerDesc.magFilter = rhi::FilterMode::Linear;
    samplerDesc.wrapU = rhi::WrapMode::ClampToEdge;
    samplerDesc.wrapV = rhi::WrapMode::ClampToEdge;
    auto sampler = m_device->createSampler(samplerDesc);

    auto loaded = std::make_unique<LoadedTexture>();
    loaded->texture = std::move(texture);
    loaded->sampler = std::move(sampler);
    return reinterpret_cast<Rml::TextureHandle>(loaded.release());
}

void RmlRenderInterface::ReleaseTexture(Rml::TextureHandle textureHandle)
{
    if (textureHandle == 0) {
        return;
    }
    // NOLINTNEXTLINE(performance-no-int-to-ptr,cppcoreguidelines-owning-memory): RmlUi handle
    delete reinterpret_cast<LoadedTexture*>(textureHandle);
}

// ---------------------------------------------------------------------------
// Scissor
// ---------------------------------------------------------------------------
void RmlRenderInterface::EnableScissorRegion(bool enable)
{
    m_scissorEnabled = enable;
}

void RmlRenderInterface::SetScissorRegion(Rml::Rectanglei region)
{
    m_scissor = region;
}

} // namespace ge::ui
