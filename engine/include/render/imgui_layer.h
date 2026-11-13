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

namespace ge
{
class Window;
}

namespace ge::render
{

class ImGuiLayer
{
public:
    ImGuiLayer(rhi::IDevice& device, ShaderSystem& shaders, Window* window = nullptr);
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

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace ge::render
