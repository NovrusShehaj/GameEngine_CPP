// engine/include/ui/rmlui_render_interface.h
// RmlUi RenderInterface over the engine RHI (M5-07).
#pragma once

#include "rhi/rhi_device.h"

#include <RmlUi/Core/RenderInterface.h>

#include <cstdint>
#include <memory>

namespace ge::render
{
class ShaderSystem;
class ShaderVariant;
} // namespace ge::render

namespace ge::ui
{

class RmlRenderInterface final : public Rml::RenderInterface
{
public:
    RmlRenderInterface(rhi::IDevice& device, render::ShaderSystem& shaders);
    ~RmlRenderInterface() override;

    RmlRenderInterface(const RmlRenderInterface&) = delete;
    RmlRenderInterface& operator=(const RmlRenderInterface&) = delete;
    RmlRenderInterface(RmlRenderInterface&&) = delete;
    RmlRenderInterface& operator=(RmlRenderInterface&&) = delete;

    // Sets the pixel size the UI lays out against.
    void setViewport(std::uint32_t width, std::uint32_t height);
    std::uint32_t viewportWidth() const noexcept
    {
        return m_viewportWidth;
    }
    std::uint32_t viewportHeight() const noexcept
    {
        return m_viewportHeight;
    }

    // Binds the pipeline and sets the viewport uniform. RmlUi calls the geometry
    // methods between beginFrame and endFrame.
    void beginFrame(rhi::ICommandList& cmd);
    void endFrame();
    std::uint32_t drawCallCount() const noexcept
    {
        return m_drawCalls;
    }

    // --- Rml::RenderInterface ------------------------------------------
    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                Rml::Span<const int> indices) override;
    void RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation,
                        Rml::TextureHandle texture) override;
    void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override;
    Rml::TextureHandle LoadTexture(Rml::Vector2i& textureDimensions,
                                   const Rml::String& source) override;
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source,
                                       Rml::Vector2i sourceDimensions) override;
    void ReleaseTexture(Rml::TextureHandle texture) override;
    void EnableScissorRegion(bool enable) override;
    void SetScissorRegion(Rml::Rectanglei region) override;

private:
    struct CompiledGeometry;
    struct LoadedTexture;

    rhi::IDevice* m_device = nullptr;
    render::ShaderSystem* m_shaders = nullptr;
    std::shared_ptr<render::ShaderVariant> m_shader;
    std::shared_ptr<rhi::IPipeline> m_pipeline;
    std::int32_t m_locViewportSize = -1;
    std::int32_t m_locTranslation = -1;
    std::shared_ptr<rhi::ITexture> m_whiteTexture;
    std::shared_ptr<rhi::ISampler> m_whiteSampler;

    rhi::ICommandList* m_commandList = nullptr;
    std::uint32_t m_viewportWidth = 1920;
    std::uint32_t m_viewportHeight = 1080;
    std::uint32_t m_drawCalls = 0;
    bool m_scissorEnabled = false;
    Rml::Rectanglei m_scissor =
        Rml::Rectanglei::FromPositionSize(Rml::Vector2i(0, 0), Rml::Vector2i(1920, 1080));
};

} // namespace ge::ui
