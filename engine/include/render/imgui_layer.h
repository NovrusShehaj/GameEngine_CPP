// engine/include/render/imgui_layer.h
// M3-09 Dear ImGui integration & GPU/CPU Frame Stats Overlay:
//  - Renders Dear ImGui draw lists exclusively through `ge::rhi` (zero GL calls
//    outside `rhi/gl46`).
//  - Supports both windowed interactive mode (`Window*`) and offscreen headless
//    context mode (`window == nullptr`) for automated golden-image verification.
//  - Public header never exposes `<imgui.h>` or `<GLFW/glfw3.h>` so installed
//    `GameEngine::engine` consumers need no external ImGui headers.
#pragma once

#include "render/scene_renderer.h"
#include "rhi/rhi_device.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace ge
{
class Window;
}

namespace ge::render
{

struct ImGuiLayerOptions {
    bool docking = false; // ImGuiConfigFlags_DockingEnable (editor shell, M4-05)
    bool keyboardNav = false;
    bool gamepadNav = false; // menus driven by a gamepad (M8-04)
    std::string iniFilename; // empty: do not persist window layout
};

class ImGuiLayer
{
public:
    ImGuiLayer(rhi::IDevice& device, ShaderSystem& shaders, Window* window = nullptr,
               const ImGuiLayerOptions& options = {});
    ~ImGuiLayer();

    ImGuiLayer(const ImGuiLayer&) = delete;
    ImGuiLayer& operator=(const ImGuiLayer&) = delete;
    ImGuiLayer(ImGuiLayer&&) = delete;
    ImGuiLayer& operator=(ImGuiLayer&&) = delete;

    void beginFrame(std::uint32_t displayWidth, std::uint32_t displayHeight, float deltaSeconds);

    // Built-in M3-09 profiler & renderer tuning HUD: FPS, frame-time graph,
    // CPU/GPU per-pass FrameGraph timers, draw/instance/triangle/culling counts,
    // RHI state-cache hit rates, and live MSAA / ToneMap / AA / Bloom / SSAO / Fog controls.
    void drawStatsAndControlsOverlay(const FrameRenderStats& stats, SceneRendererConfig& config,
                                     bool* outRequestShaderReload = nullptr,
                                     bool* outRequestScreenshot = nullptr);

    void endFrameAndRender(rhi::ICommandList& cmd, rhi::IFramebuffer* targetFramebuffer,
                           std::uint32_t framebufferWidth, std::uint32_t framebufferHeight);

    // Makes an RHI texture drawable with ImGui::Image (M4-05 editor viewport).
    // Returns the ImTextureID value; the layer keeps the texture alive until
    // releaseTexture() or destruction.
    std::uint64_t textureId(const std::shared_ptr<rhi::ITexture>& texture);
    void releaseTexture(const std::shared_ptr<rhi::ITexture>& texture);

    // The Dear ImGui context, for tools that build UI with ImGui directly.
    void* context() const noexcept;
    void makeCurrent() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace ge::render
