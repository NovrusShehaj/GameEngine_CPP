// tests/m4_editor_gl_tests.cpp
// M4-05 geeditor UI on a real OpenGL 4.6 context, driven by synthetic Dear ImGui
// input (no window system events, so the tests are deterministic):
//   - the docked shell builds its default layout (Viewport, Hierarchy,
//     Inspector, Assets, Console);
//   - a left click in the viewport picks the entity under the cursor;
//   - dragging the X handle of the transform gizmo moves the entity along X as
//     one undo step, and Ctrl+Z through the shortcut handler undoes it;
//   - M4 exit gate: a texture edit on disk is auto-cooked by the editor's source
//     watcher and visible in the editor viewport in under 2 s.
#include "gl_context_support.h"

#include "assets/asset_system.h"
#include "core/job_system.h"
#include "editor/editor_context.h"
#include "editor/picking.h"
#include "editor_ui.h"
#include "render/imgui_layer.h"
#include "render/shader_system.h"
#include "scene/scene_document.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <glm/glm.hpp>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#ifdef _WIN32
#include <process.h>
#define GE_EDITOR_GL_PID _getpid()
#else
#include <unistd.h>
#define GE_EDITOR_GL_PID getpid()
#endif

using namespace ge;
using namespace ge::editor;

namespace
{

constexpr std::uint32_t kW = 1280;
constexpr std::uint32_t kH = 720;

void writeTga(const std::filesystem::path& file, std::uint8_t r, std::uint8_t g, std::uint8_t b)
{
    std::vector<std::uint8_t> tga(std::size_t{18 + 64}, 0u);
    tga[2] = 2u;
    tga[12] = 4u;
    tga[14] = 4u;
    tga[16] = 32u;
    for (std::size_t i = 0; i < 16u; ++i) {
        tga[18u + i * 4u + 0u] = b;
        tga[18u + i * 4u + 1u] = g;
        tga[18u + i * 4u + 2u] = r;
        tga[18u + i * 4u + 3u] = 255u;
    }
    std::ofstream f(file, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(tga.data()), static_cast<std::streamsize>(tga.size()));
}

struct EditorProject {
    std::filesystem::path root;
    explicit EditorProject(const std::string& tag)
    {
        root = std::filesystem::temp_directory_path() /
               ("ge_m4_editor_gl_" + tag + "_" + std::to_string(GE_EDITOR_GL_PID));
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
        std::filesystem::create_directories(root / "meshes", ec);
        std::filesystem::create_directories(root / "textures", ec);
        std::ofstream(root / "meshes/crate.obj")
            << "v -0.5 -0.5 -0.5\nv 0.5 -0.5 -0.5\nv 0.5 0.5 -0.5\nv -0.5 0.5 -0.5\n"
               "v -0.5 -0.5 0.5\nv 0.5 -0.5 0.5\nv 0.5 0.5 0.5\nv -0.5 0.5 0.5\n"
               "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"
               "f 1/1 3/3 2/2\nf 1/1 4/4 3/3\nf 5/1 6/2 7/3\nf 5/1 7/3 8/4\n"
               "f 1/1 5/2 8/3\nf 1/1 8/3 4/4\nf 2/1 3/4 7/3\nf 2/1 7/3 6/2\n"
               "f 1/1 2/2 6/3\nf 1/1 6/3 5/4\nf 4/1 8/2 7/3\nf 4/1 7/3 3/4\n";
        writeTga(root / "textures/paint.tga", 30u, 220u, 40u); // green
        std::ofstream(root / "textures/crate.mat")
            << "name = CrateMat\nbase_color_texture = paint.tga\nroughness = 0.8\n";
    }
    ~EditorProject()
    {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
    EditorProject(const EditorProject&) = delete;
    EditorProject& operator=(const EditorProject&) = delete;
    EditorProject(EditorProject&&) = delete;
    EditorProject& operator=(EditorProject&&) = delete;
};

std::shared_ptr<rhi::IFramebuffer> makeWindowTarget(rhi::IDevice& dev)
{
    rhi::TextureDesc c;
    c.dimension = rhi::TextureDimension::Tex2D;
    c.format = rhi::TextureFormat::RGBA8_UNORM;
    c.width = kW;
    c.height = kH;
    c.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled |
              rhi::TextureUsage::TransferSrc;
    c.debugName = "EditorTest:Window";
    rhi::FramebufferDesc fb;
    fb.colorAttachments = {{dev.createTexture(c), 0, 0, false}};
    fb.width = kW;
    fb.height = kH;
    fb.debugName = "EditorTest:WindowFBO";
    return dev.createFramebuffer(fb);
}

// The editor's process shell, minus the OS window: the same objects geeditor's
// main.cpp creates, in the same order, rendering into an offscreen "window".
struct EditorHarness {
    rhi::IDevice& dev;
    EditorContext& ctx;
    JobSystem jobs{2};
    render::ShaderSystem shaders;
    render::ImGuiLayer imgui;
    assets::AssetSystem assets;
    std::unique_ptr<EditorUi> ui;
    std::shared_ptr<rhi::IFramebuffer> window;

    static render::ImGuiLayerOptions options()
    {
        render::ImGuiLayerOptions o;
        o.docking = true;
        return o;
    }

    EditorHarness(rhi::IDevice& device, EditorContext& context)
        : dev(device), ctx(context), shaders(device), imgui(device, shaders, nullptr, options()),
          assets(device, &jobs)
    {
        ui = std::make_unique<EditorUi>(ctx, dev, jobs, imgui, assets);
        window = makeWindowTarget(dev);
        imgui.makeCurrent();
        // Deterministic input: process every queued event in the frame it was sent.
        ImGui::GetIO().ConfigInputTrickleEventQueue = false;
    }
    ~EditorHarness()
    {
        ui.reset();
    }
    EditorHarness(const EditorHarness&) = delete;
    EditorHarness& operator=(const EditorHarness&) = delete;
    EditorHarness(EditorHarness&&) = delete;
    EditorHarness& operator=(EditorHarness&&) = delete;

    // One editor frame, in geeditor's order: simulation, 3D view, ImGui pass.
    void frame(double dt = 1.0 / 60.0)
    {
        ui->update(dt);
        ui->renderViewport();
        imgui.beginFrame(kW, kH, static_cast<float>(dt));
        ui->drawFrame(static_cast<float>(dt));
        imgui.endFrameAndRender(dev.immediateCommandList(), window.get(), kW, kH);
    }
    void frames(int n)
    {
        for (int i = 0; i < n; ++i) {
            frame();
        }
    }
    // Runs frames until every renderable the edit scene references is bound.
    bool settle(int maxFrames = 600)
    {
        for (int i = 0; i < maxFrames; ++i) {
            frame();
            if (ui->binder().pendingCount() == 0 && ui->binder().boundMeshRenderers() > 0 &&
                ui->viewportTarget() != nullptr) {
                frames(2);
                return true;
            }
        }
        return false;
    }

    ImGuiIO& io()
    {
        imgui.makeCurrent();
        return ImGui::GetIO();
    }
    void mouseTo(const glm::vec2& screen)
    {
        io().AddMousePosEvent(screen.x, screen.y);
        frame();
    }
    void mouseButton(int button, bool down)
    {
        io().AddMouseButtonEvent(button, down);
        frame();
    }
    void key(ImGuiKey k, bool down)
    {
        io().AddKeyEvent(k, down);
    }

    glm::vec2 screenOf(const glm::dvec3& world) const
    {
        glm::vec2 px(0.0f);
        projectToScreen(ui->viewCamera(), world, ui->viewportRect().size, px);
        return ui->viewportRect().min + px;
    }

    // Mean colour of a (2r+1)^2 block of the viewport target around a world point.
    glm::vec3 viewportColorAt(const glm::dvec3& world, int r = 3) const
    {
        glm::vec2 px(0.0f);
        if (!projectToScreen(ui->viewCamera(), world, ui->viewportRect().size, px)) {
            return glm::vec3(-1.0f);
        }
        const glm::uvec2 size = ui->viewportTargetSize();
        const std::vector<std::uint8_t> pixels = ui->viewportTarget()->readPixelsRGBA8(0);
        glm::vec3 sum(0.0f);
        int n = 0;
        for (int dy = -r; dy <= r; ++dy) {
            for (int dx = -r; dx <= r; ++dx) {
                const int x = static_cast<int>(px.x) + dx;
                // Readback rows are bottom-up; projectToScreen is top-down.
                const int y = static_cast<int>(size.y) - 1 - (static_cast<int>(px.y) + dy);
                if (x < 0 || y < 0 || x >= static_cast<int>(size.x) ||
                    y >= static_cast<int>(size.y)) {
                    continue;
                }
                const std::size_t i =
                    (static_cast<std::size_t>(y) * size.x + static_cast<std::size_t>(x)) * 4u;
                sum += glm::vec3(pixels[i], pixels[i + 1], pixels[i + 2]);
                ++n;
            }
        }
        return n > 0 ? sum / static_cast<float>(n) : glm::vec3(-1.0f);
    }
};

std::unique_ptr<EditorContext> openEditor(const EditorProject& p)
{
    EditorConfig cfg;
    cfg.projectRoot = p.root;
    auto ctx = std::make_unique<EditorContext>(cfg);
    std::string err;
    REQUIRE(ctx->openProject(&err));
    REQUIRE(ctx->cook().success);
    return ctx;
}

// A lit level with one textured crate at `cratePos`; returns the crate's path.
IdPath buildCrateLevel(EditorContext& ctx, const glm::dvec3& cratePos)
{
    std::string err;
    ctx.newDocument(scene::DocumentKind::Level, "EditorGl");
    IdPath sun;
    REQUIRE(ctx.createEntity("Sun", {}, {"Light"}, &sun, &err));
    REQUIRE(ctx.setPropertyJson(sun, "Light", "type", json::Value::string("Directional"), &err));
    REQUIRE(ctx.setProperty(sun, "Light", "intensity", scene::PropertyValue(4.0f), &err));
    IdPath crate;
    REQUIRE(ctx.createEntity("Crate", {}, {"MeshRenderer"}, &crate, &err));
    REQUIRE(ctx.setProperty(crate, "MeshRenderer", "mesh",
                            scene::PropertyValue(ctx.resolveAsset("meshes/crate.obj")), &err));
    REQUIRE(ctx.setProperty(crate, "MeshRenderer", "materials",
                            scene::PropertyValue(std::vector<assets::AssetGuid>{
                                ctx.resolveAsset("textures/crate.mat")}),
                            &err));
    REQUIRE(ctx.setProperty(crate, "Transform", "position", scene::PropertyValue(cratePos), &err));
    return crate;
}

// Points the editor camera at `target` from the front-right, and the sun along
// the view direction so every visible face is lit.
void frameTarget(EditorContext& ctx, EditorUi& ui, const IdPath& sun, const glm::dvec3& target)
{
    EditorCamera& cam = ui.camera();
    cam.yawRadians = glm::radians(-150.0f);
    cam.pitchRadians = glm::radians(-20.0f);
    cam.focus(target, 0.9);
    std::string err;
    REQUIRE(ctx.setProperty(sun, "Light", "direction",
                            scene::PropertyValue(glm::vec3(cam.forward())), &err));
}

glm::dvec3 positionOf(EditorContext& ctx, const IdPath& path)
{
    scene::PropertyValue v;
    REQUIRE(ctx.getProperty(path, "Transform", "position", v));
    return std::get<glm::dvec3>(v);
}

} // namespace

TEST_CASE("m4-05 geeditor UI: docked shell, viewport click picking, gizmo drag and Ctrl+Z on "
          "real GL")
{
    rhi::IDevice& dev = ge_test::device();
    dev.resetDebugErrorCount();
    EditorProject project("ui");
    auto ctx = openEditor(project);
    const glm::dvec3 cratePos(0.0, 1.0, 0.0);
    const IdPath crate = buildCrateLevel(*ctx, cratePos);
    const IdPath sun{1};
    REQUIRE(ctx->commands().size() > 0u);

    EditorHarness h(dev, *ctx);
    frameTarget(*ctx, *h.ui, sun, cratePos);
    REQUIRE(h.settle());

    // --- Docked shell: every panel exists, is docked, and sits where the
    // default layout puts it.
    h.imgui.makeCurrent();
    const char* panels[] = {"Viewport", "Hierarchy", "Inspector", "Assets", "Console"};
    for (const char* name : panels) {
        const ImGuiWindow* w = ImGui::FindWindowByName(name);
        CHECK(w != nullptr);
        if (w != nullptr) {
            CHECK(w->DockIsActive);
        }
    }
    const ImGuiWindow* viewportWin = ImGui::FindWindowByName("Viewport");
    const ImGuiWindow* hierarchyWin = ImGui::FindWindowByName("Hierarchy");
    const ImGuiWindow* inspectorWin = ImGui::FindWindowByName("Inspector");
    const ImGuiWindow* assetsWin = ImGui::FindWindowByName("Assets");
    REQUIRE(viewportWin != nullptr && hierarchyWin != nullptr && inspectorWin != nullptr &&
            assetsWin != nullptr);
    CHECK(hierarchyWin->Pos.x < viewportWin->Pos.x);
    CHECK(inspectorWin->Pos.x > viewportWin->Pos.x);
    CHECK(assetsWin->Pos.y > viewportWin->Pos.y);
    CHECK(h.ui->viewportRect().size.x > 400.0f);
    CHECK(h.ui->viewportRect().size.y > 200.0f);

    // The crate is on screen and actually drawn (textured green).
    const glm::vec3 before = h.viewportColorAt(cratePos);
    std::printf("  viewport %gx%g, crate colour %.0f %.0f %.0f\n",
                static_cast<double>(h.ui->viewportRect().size.x),
                static_cast<double>(h.ui->viewportRect().size.y), static_cast<double>(before.r),
                static_cast<double>(before.g), static_cast<double>(before.b));
    CHECK(before.g > before.r + 20.0f);
    CHECK(before.g > before.b + 20.0f);

    // --- Click picking: nothing selected, click the crate.
    ctx->clearSelection();
    const glm::vec2 crateScreen = h.screenOf(cratePos);
    h.mouseTo(crateScreen);
    CHECK(h.ui->viewportRect().hovered);
    h.mouseButton(ImGuiMouseButton_Left, true);
    h.mouseButton(ImGuiMouseButton_Left, false);
    CHECK(ctx->primarySelection().value_or(IdPath{}) == crate);

    // Clicking empty space clears the selection; clicking the crate again selects it.
    h.mouseTo(h.ui->viewportRect().min + glm::vec2(12.0f, 12.0f));
    h.mouseButton(ImGuiMouseButton_Left, true);
    h.mouseButton(ImGuiMouseButton_Left, false);
    CHECK(ctx->selection().empty());
    h.mouseTo(crateScreen);
    h.mouseButton(ImGuiMouseButton_Left, true);
    h.mouseButton(ImGuiMouseButton_Left, false);
    REQUIRE(ctx->primarySelection().has_value());
    h.frames(2); // gizmo geometry for the new selection

    // --- Gizmo: grab the X arrow near its tip and drag along it on screen.
    Gizmo& gizmo = h.ui->gizmo();
    REQUIRE(gizmo.mode() == GizmoMode::Translate);
    REQUIRE(gizmo.visible());
    const glm::vec2 origin = h.ui->viewportRect().min + gizmo.originPixel();
    glm::vec2 tip = origin;
    for (const GizmoSegment& s : gizmo.segments()) {
        if (s.handle != GizmoHandle::X) {
            continue;
        }
        for (const glm::vec2& p : {s.a, s.b}) {
            const glm::vec2 sp = h.ui->viewportRect().min + p;
            if (glm::length(sp - origin) > glm::length(tip - origin)) {
                tip = sp;
            }
        }
    }
    REQUIRE(glm::length(tip - origin) > 30.0f);
    const glm::vec2 dir = glm::normalize(tip - origin);
    const glm::vec2 grab = origin + (tip - origin) * 0.85f;
    REQUIRE(gizmo.hitTest(grab - h.ui->viewportRect().min) == GizmoHandle::X);

    const std::size_t undoBefore = ctx->commands().cursor();
    h.mouseTo(grab);
    h.mouseButton(ImGuiMouseButton_Left, true);
    CHECK(gizmo.dragging());
    for (int step = 1; step <= 8; ++step) {
        h.mouseTo(grab + dir * (10.0f * static_cast<float>(step)));
    }
    h.mouseButton(ImGuiMouseButton_Left, false);
    CHECK(!gizmo.dragging());

    const glm::dvec3 moved = positionOf(*ctx, crate);
    std::printf("  gizmo drag moved the crate to (%.3f, %.3f, %.3f)\n", moved.x, moved.y, moved.z);
    CHECK(moved.x > cratePos.x + 0.2);
    CHECK(std::abs(moved.y - cratePos.y) < 1e-9);
    CHECK(std::abs(moved.z - cratePos.z) < 1e-9);
    // The whole drag is one undo step, and the selection did not change.
    CHECK(ctx->commands().cursor() == undoBefore + 1u);
    CHECK(ctx->primarySelection().value_or(IdPath{}) == crate);
    CHECK(ctx->isDirty());

    // --- Ctrl+Z through the shortcut handler restores the position exactly.
    h.mouseTo(h.ui->viewportRect().min + glm::vec2(-40.0f, -40.0f)); // off the viewport
    h.key(ImGuiMod_Ctrl, true);
    h.key(ImGuiKey_LeftCtrl, true);
    h.key(ImGuiKey_Z, true);
    h.frame();
    h.key(ImGuiKey_Z, false);
    h.key(ImGuiKey_LeftCtrl, false);
    h.key(ImGuiMod_Ctrl, false);
    h.frame();
    const glm::dvec3 restored = positionOf(*ctx, crate);
    CHECK(restored == cratePos);
    CHECK(ctx->commands().cursor() == undoBefore);

    // The console captured the engine log through the Logger listener.
    bool sawReady = false;
    for (const std::string& line : h.ui->consoleLines()) {
        sawReady = sawReady || line.find("geeditor ready") != std::string::npos;
    }
    CHECK(sawReady);
    CHECK(dev.debugErrorCount() == 0);
}

TEST_CASE("m4 exit gate (editor): a texture edit is auto-cooked and visible in the editor "
          "viewport in < 2 s")
{
    rhi::IDevice& dev = ge_test::device();
    dev.resetDebugErrorCount();
    EditorProject project("hotreload");
    auto ctx = openEditor(project);
    const glm::dvec3 cratePos(0.0, 1.0, 0.0);
    buildCrateLevel(*ctx, cratePos);

    EditorHarness h(dev, *ctx);
    frameTarget(*ctx, *h.ui, IdPath{1}, cratePos);
    REQUIRE(h.settle());
    // Let the watcher take its first look at the tree before the edit.
    for (int i = 0; i < 12; ++i) {
        h.frame(0.05);
    }
    const std::uint64_t cooksBefore = h.ui->autoCookCount();

    const glm::vec3 green = h.viewportColorAt(cratePos);
    CHECK(green.g > green.r + 20.0f);
    CHECK(green.g > green.b + 20.0f);

    // Edit the texture on disk (green -> blue) and keep the editor running with
    // real frame times until the viewport shows the new colour.
    const auto t0 = std::chrono::steady_clock::now();
    writeTga(project.root / "textures/paint.tga", 25u, 35u, 235u);
    double elapsed = 0.0;
    glm::vec3 now = green;
    auto last = t0;
    bool visible = false;
    while (elapsed < 5.0) {
        const auto t = std::chrono::steady_clock::now();
        h.frame(std::chrono::duration<double>(t - last).count());
        last = t;
        now = h.viewportColorAt(cratePos);
        elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (now.b > now.g + 20.0f && now.b > now.r + 20.0f) {
            visible = true;
            break;
        }
    }
    std::printf("  texture edit -> visible in the editor viewport: %.3f s (auto-cook %.3f s, "
                "colour %.0f %.0f %.0f)\n",
                elapsed, h.ui->lastAutoCookSeconds(), static_cast<double>(now.r),
                static_cast<double>(now.g), static_cast<double>(now.b));
    if (!visible) {
        for (const std::string& line : h.ui->consoleLines()) {
            std::printf("    console: %s\n", line.c_str());
        }
    }
    CHECK(visible);
    CHECK(elapsed < 2.0);
    CHECK(h.ui->autoCookCount() == cooksBefore + 1u);
    CHECK(dev.debugErrorCount() == 0);
}
