// tools/geeditor/app/editor_ui.h
// geeditor's Dear ImGui interface (M4-05).
//
// Docked shell with: Viewport (offscreen SceneRenderer target, fly/orbit camera,
// click picking, transform gizmo, drag-and-drop asset placement), Hierarchy
// (tree, drag-and-drop reparenting, context menu), Inspector (reflected
// component widgets, prefab override markers and revert, add/remove component),
// Asset Browser (filter, drag source, open/place, cook), Console (log and the
// script console) and a status bar. Every edit goes through EditorContext.
//
// The UI is a library so the real-GL tests drive it with synthetic ImGui input.
#pragma once

#include "assets/asset_system.h"
#include "core/job_system.h"
#include "editor/editor_context.h"
#include "editor/editor_script.h"
#include "editor/editor_tools.h"
#include "editor/gizmo.h"
#include "editor/picking.h"
#include "render/imgui_layer.h"
#include "render/render_world.h"
#include "render/scene_asset_binder.h"
#include "render/scene_renderer.h"
#include "rhi/rhi_device.h"

#include <glm/glm.hpp>

#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace ge::editor
{

struct ViewportRect {
    glm::vec2 min{0.0f}; // screen pixels of the viewport image
    glm::vec2 size{0.0f};
    bool hovered = false;
};

class EditorUi
{
public:
    EditorUi(EditorContext& ctx, rhi::IDevice& device, JobSystem& jobs, render::ImGuiLayer& imgui,
             assets::AssetSystem& assets);
    ~EditorUi();
    EditorUi(const EditorUi&) = delete;
    EditorUi& operator=(const EditorUi&) = delete;
    EditorUi(EditorUi&&) = delete;
    EditorUi& operator=(EditorUi&&) = delete;

    // Simulation-side per-frame work: source watching + auto-cook, asset hot
    // reload, renderable binding, play-mode ticks, script stepping.
    void update(double deltaSeconds);
    // Renders the 3D view into the viewport target (before the ImGui pass).
    void renderViewport();
    // Builds the ImGui frame (between ImGuiLayer::beginFrame and endFrameAndRender).
    void drawFrame(float deltaSeconds);

    // Automation (tests, --script).
    void runScriptFile(const std::filesystem::path& file);
    bool scriptRunning() const noexcept
    {
        return !m_scriptLines.empty();
    }
    bool scriptFailed() const noexcept
    {
        return m_scriptFailed;
    }
    bool quitRequested() const noexcept
    {
        return m_quit;
    }
    void requestQuit() noexcept
    {
        m_quit = true;
    }
    const ViewportRect& viewportRect() const noexcept
    {
        return m_viewport;
    }
    EditorCamera& camera() noexcept
    {
        return m_camera;
    }
    Gizmo& gizmo() noexcept
    {
        return m_gizmo;
    }
    const Camera& viewCamera() const noexcept
    {
        return m_viewCamera;
    }
    std::vector<std::string> consoleLines() const;
    void log(const std::string& line);
    // Seconds from a source change being detected to the cook finishing (last).
    double lastAutoCookSeconds() const noexcept
    {
        return m_lastAutoCookSeconds;
    }
    std::uint64_t autoCookCount() const noexcept
    {
        return m_autoCooks;
    }
    void setAutoCook(bool enabled) noexcept
    {
        m_autoCook = enabled;
    }
    render::SceneRenderer& renderer() noexcept
    {
        return *m_renderer;
    }
    render::SceneAssetBinder& binder() noexcept
    {
        return *m_editBinder;
    }
    // The offscreen 3D view (GL bottom-left origin); null before the first frame.
    rhi::IFramebuffer* viewportTarget() const noexcept
    {
        return m_viewportTarget.get();
    }
    glm::uvec2 viewportTargetSize() const noexcept
    {
        return {m_targetW, m_targetH};
    }
    // Picks at a pixel inside the viewport (viewport-local coordinates).
    std::optional<PickHit> pickAt(const glm::vec2& viewportPixel);

private:
    void buildDefaultLayout(unsigned int dockspaceId);
    void drawMenuBar();
    void drawToolbar();
    void drawViewport(float dt);
    void drawHierarchy();
    void drawHierarchyNode(const IdPath& path);
    void drawInspector();
    void drawAssetBrowser();
    void drawConsole();
    void drawStatusBar();
    void drawPopups();
    void handleShortcuts();
    void ensureViewportTarget(std::uint32_t width, std::uint32_t height);
    void focusSelection();
    void runCommandLine(const std::string& line);
    bool reportResult(bool ok, const std::string& err, const std::string& what);

    EditorContext& m_ctx;
    rhi::IDevice& m_device;
    render::ImGuiLayer& m_imgui;
    assets::AssetSystem& m_assets;

    std::unique_ptr<render::SceneRenderer> m_renderer;
    render::RenderWorldExtractor m_extractor;
    render::RenderWorld m_world;
    std::unique_ptr<render::SceneAssetBinder> m_editBinder;
    std::unique_ptr<render::SceneAssetBinder> m_playBinder;
    std::uint64_t m_boundPlayRevision = 0;

    std::shared_ptr<rhi::ITexture> m_viewportColor;
    std::shared_ptr<rhi::IFramebuffer> m_viewportTarget;
    std::uint64_t m_viewportTexId = 0;
    std::uint32_t m_targetW = 0;
    std::uint32_t m_targetH = 0;
    ViewportRect m_viewport;

    EditorCamera m_camera;
    Camera m_viewCamera;
    Gizmo m_gizmo;
    PickingGeometry m_pickGeometry;
    std::uint64_t m_gizmoMergeKey = 0;
    std::uint64_t m_nextMergeKey = 1u << 20u;

    SourceWatcher m_watcher;
    bool m_autoCook = true;
    double m_watchAccumulator = 0.0;
    double m_lastAutoCookSeconds = 0.0;
    std::uint64_t m_autoCooks = 0;

    EditorScript m_script;
    std::deque<std::string> m_scriptLines;
    bool m_scriptFailed = false;
    bool m_quit = false;

    mutable std::mutex m_logMutex;
    std::deque<std::string> m_console;
    char m_consoleInput[512] = {};
    char m_assetFilter[128] = {};
    int m_assetTypeFilter = 0;
    char m_renameBuffer[256] = {};
    char m_pathBuffer[512] = {};
    IdPath m_renaming;
    IdPath m_prefabTarget;
    bool m_openSaveAs = false;
    bool m_openMakePrefab = false;
    bool m_openNewDoc = false;
    int m_newDocKind = 0;
    bool m_layoutBuilt = false;
    bool m_showStats = false;
    float m_fpsSmoothed = 60.0f;
};

} // namespace ge::editor
