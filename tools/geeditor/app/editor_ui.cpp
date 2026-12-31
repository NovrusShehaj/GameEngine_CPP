// tools/geeditor/app/editor_ui.cpp (M4-05)
#include "editor_ui.h"

#include "core/Transform.h"
#include "core/log.h"
#include "scene/components.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>

namespace ge::editor
{

namespace
{

ImVec2 toIm(const glm::vec2& v)
{
    return ImVec2(v.x, v.y);
}

glm::vec2 toGlm(const ImVec2& v)
{
    return glm::vec2(v.x, v.y);
}

ImU32 handleColor(GizmoHandle h, bool hot)
{
    const auto c = [hot](int r, int g, int b) {
        return hot ? IM_COL32(255, 230, 80, 255) : IM_COL32(r, g, b, 255);
    };
    switch (h) {
    case GizmoHandle::X:
    case GizmoHandle::YZ:
        return c(230, 70, 70);
    case GizmoHandle::Y:
    case GizmoHandle::XZ:
        return c(90, 210, 90);
    case GizmoHandle::Z:
    case GizmoHandle::XY:
        return c(80, 130, 240);
    default:
        return c(230, 230, 230);
    }
}

const char* typeLabel(assets::AssetType t)
{
    switch (t) {
    case assets::AssetType::Mesh:
        return "Mesh";
    case assets::AssetType::Texture:
        return "Texture";
    case assets::AssetType::Material:
        return "Material";
    case assets::AssetType::Shader:
        return "Shader";
    case assets::AssetType::Audio:
        return "Audio";
    case assets::AssetType::Scene:
        return "Model";
    case assets::AssetType::Prefab:
        return "Prefab";
    case assets::AssetType::Level:
        return "Level";
    case assets::AssetType::Skeleton:
        return "Skeleton";
    case assets::AssetType::Clip:
        return "Clip";
    default:
        return "?";
    }
}

// ImGui's flag types are signed int enums; combine them through unsigned
// arithmetic instead of signed bitwise operators.
template <typename... Flags>
constexpr int imguiFlags(Flags... flags)
{
    return static_cast<int>((0u | ... | static_cast<unsigned>(flags)));
}

constexpr const char* kAssetPayload = "GE_ASSET";
constexpr const char* kEntityPayload = "GE_ENTITY";

struct AssetPayload {
    std::uint64_t hi;
    std::uint64_t lo;
};

struct EntityPayload {
    std::uint64_t ids[8];
    std::uint32_t count;
};

EntityPayload toPayload(const IdPath& p)
{
    EntityPayload out{};
    out.count = static_cast<std::uint32_t>(std::min<std::size_t>(p.size(), 8u));
    for (std::uint32_t i = 0; i < out.count; ++i) {
        out.ids[i] = p[i];
    }
    return out;
}

IdPath fromPayload(const EntityPayload& p)
{
    return IdPath(p.ids, p.ids + p.count);
}

} // namespace

EditorUi::EditorUi(EditorContext& ctx, rhi::IDevice& device, JobSystem& jobs,
                   render::ImGuiLayer& imgui, assets::AssetSystem& assets)
    : m_ctx(ctx), m_device(device), m_imgui(imgui), m_assets(assets),
      m_pickGeometry(ctx.config().cacheRoot), m_watcher(ctx.config().projectRoot), m_script(ctx)
{
    render::SceneRendererConfig rc;
    rc.width = 640;
    rc.height = 360;
    rc.msaaSamples = 1;
    m_renderer = std::make_unique<render::SceneRenderer>(device, jobs, rc);
    // The viewport loads exactly what the in-process cook writes.
    if (!assets.setCookCacheRoot(ctx.config().cacheRoot)) {
        log("! cannot use cook cache " + ctx.config().cacheRoot.string());
    }
    m_editBinder = std::make_unique<render::SceneAssetBinder>(assets, ctx.registry());
    Logger::setListener([this](LogLevel level, const std::string& msg) {
        if (level >= LogLevel::Info) {
            log(std::string("[") + logLevelName(level) + "] " + msg);
        }
    });
    log("geeditor ready. Project: " + ctx.config().projectRoot.string());
}

EditorUi::~EditorUi()
{
    Logger::setListener({});
    if (m_viewportColor) {
        m_imgui.releaseTexture(m_viewportColor);
    }
}

void EditorUi::log(const std::string& line)
{
    std::lock_guard<std::mutex> lock(m_logMutex);
    m_console.push_back(line);
    while (m_console.size() > 2000u) {
        m_console.pop_front();
    }
}

std::vector<std::string> EditorUi::consoleLines() const
{
    std::lock_guard<std::mutex> lock(m_logMutex);
    return {m_console.begin(), m_console.end()};
}

bool EditorUi::reportResult(bool ok, const std::string& err, const std::string& what)
{
    if (!ok && !err.empty()) {
        log("! " + what + ": " + err);
    }
    return ok;
}

void EditorUi::runCommandLine(const std::string& line)
{
    std::string out;
    const bool ok = m_script.executeLine(line, out);
    log("> " + line);
    if (!out.empty()) {
        log((ok ? "  " : "! ") + out);
    }
}

void EditorUi::runScriptFile(const std::filesystem::path& file)
{
    std::ifstream in(file);
    if (!in) {
        log("! cannot open script " + file.string());
        m_scriptFailed = true;
        return;
    }
    std::string line;
    while (std::getline(in, line)) {
        m_scriptLines.push_back(line);
    }
    log("running script " + file.string() + " (" + std::to_string(m_scriptLines.size()) +
        " lines, one per frame)");
}

// ===========================================================================
// Per-frame simulation work
// ===========================================================================

void EditorUi::update(double deltaSeconds)
{
    // Scripts run one line per frame, so the UI renders between edits exactly as
    // it does for a person using the editor.
    if (!m_scriptLines.empty() && !m_scriptFailed) {
        const std::string line = m_scriptLines.front();
        m_scriptLines.pop_front();
        std::string out;
        const bool ok = m_script.executeLine(line, out);
        if (!line.empty() && line.front() != '#') {
            log("> " + line);
            if (!out.empty()) {
                log((ok ? "  " : "! ") + out);
            }
        }
        if (!ok) {
            m_scriptFailed = true;
            m_scriptLines.clear();
        }
    }

    // Source watching: edits to project files are cooked within a fraction of
    // a second and hot-reloaded into the running editor (M4 exit gate).
    m_watchAccumulator += deltaSeconds;
    if (m_autoCook && m_watchAccumulator >= 0.1) {
        m_watchAccumulator = 0.0;
        const auto changed = m_watcher.poll();
        if (!changed.empty()) {
            const auto t0 = std::chrono::steady_clock::now();
            const cook::CookSummary s = m_ctx.cook();
            m_watcher.reset(); // .meta writes and the cook itself are not edits
            m_pickGeometry.invalidate();
            m_lastAutoCookSeconds =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            ++m_autoCooks;
            if (!s.success) {
                log("! auto-cook failed: " +
                    (s.errors.empty() ? std::string("?") : s.errors.front()));
            } else if (s.cookedAssets > 0) {
                log("auto-cook: " + std::to_string(s.cookedAssets) + " asset(s) after edits to " +
                    changed.front() + (changed.size() > 1 ? " and others" : ""));
            }
        }
    }
    m_assets.processMainThreadQueue();
    m_assets.pollHotReload();

    if (m_ctx.isPlaying()) {
        m_ctx.tick(deltaSeconds);
        if (!m_playBinder || m_boundPlayRevision != m_ctx.worldRevision()) {
            m_playBinder = std::make_unique<render::SceneAssetBinder>(m_assets, m_ctx.registry());
            m_boundPlayRevision = m_ctx.worldRevision();
        }
        m_playBinder->update(m_ctx.activeScene());
    } else {
        m_playBinder.reset();
    }
    m_editBinder->update(m_ctx.editScene());
}

void EditorUi::ensureViewportTarget(std::uint32_t width, std::uint32_t height)
{
    width = std::max(width, 16u);
    height = std::max(height, 16u);
    if (m_viewportTarget && width == m_targetW && height == m_targetH) {
        return;
    }
    if (m_viewportColor) {
        m_imgui.releaseTexture(m_viewportColor);
    }
    rhi::TextureDesc color;
    color.dimension = rhi::TextureDimension::Tex2D;
    color.format = rhi::TextureFormat::RGBA8_UNORM;
    color.width = width;
    color.height = height;
    color.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled |
                  rhi::TextureUsage::TransferSrc;
    color.debugName = "Editor:ViewportColor";
    rhi::TextureDesc depth;
    depth.dimension = rhi::TextureDimension::Tex2D;
    depth.format = rhi::TextureFormat::DEPTH32F;
    depth.width = width;
    depth.height = height;
    depth.usage = rhi::TextureUsage::DepthStencilAttachment;
    depth.debugName = "Editor:ViewportDepth";
    m_viewportColor = m_device.createTexture(color);
    rhi::FramebufferDesc fb;
    fb.colorAttachments = {{m_viewportColor, 0, 0, false}};
    fb.hasDepth = true;
    fb.depthAttachment = {m_device.createTexture(depth), 0, 0, false};
    fb.width = width;
    fb.height = height;
    fb.debugName = "Editor:Viewport";
    m_viewportTarget = m_device.createFramebuffer(fb);
    m_viewportTexId = m_imgui.textureId(m_viewportColor);
    m_targetW = width;
    m_targetH = height;
    m_renderer->resize(width, height);
}

void EditorUi::renderViewport()
{
    if (m_targetW == 0 || !m_viewportTarget) {
        return;
    }
    Scene& scene = m_ctx.activeScene();
    const glm::vec2 size(static_cast<float>(m_targetW), static_cast<float>(m_targetH));
    if (m_ctx.isPlaying()) {
        scene.camera().setViewportSize(m_targetW, m_targetH);
    } else {
        m_camera.apply(scene.camera(), size);
    }
    m_viewCamera = scene.camera();
    scene.updateTransforms();

    render::DebugDraw& dd = m_renderer->debugDraw();
    dd.clear();
    if (!m_ctx.isPlaying()) {
        dd.addGrid(0.0, 20, 1.0f);
        const ECSManager& ecs = scene.ecs();
        for (std::size_t slot = 0; slot < ecs.capacity(); ++slot) {
            const Entity e = ecs.findEntity(static_cast<EntityIndex>(slot));
            if (!e.isValid() || ecs.hasComponent<TransientComponent>(e)) {
                continue;
            }
            const bool icon = ecs.hasComponent<LightComponent>(e) ||
                              ecs.hasComponent<CameraComponent>(e) ||
                              ecs.hasComponent<SpawnPointComponent>(e);
            IdPath path;
            const bool selected = m_ctx.pathOf(e, path) && m_ctx.isSelected(path);
            if (icon) {
                dd.addSphere(scene.worldPosition(e), static_cast<float>(kIconPickRadius),
                             selected ? glm::vec4(1, 0.85f, 0.2f, 1)
                                      : glm::vec4(0.8f, 0.8f, 0.8f, 1));
            }
            if (selected) {
                dd.addAxes(scene.worldPosition(e), 0.6f);
                if (const auto* r = ecs.tryGetComponent<render::RenderableComponent>(e);
                    r != nullptr && r->mesh) {
                    const render::AABB local = r->mesh->localBounds();
                    // World AABB of the transformed local box.
                    const glm::mat4 m = scene.worldMatrix(e);
                    const glm::dvec3 wp = scene.worldPosition(e);
                    glm::dvec3 mn(1e300);
                    glm::dvec3 mx(-1e300);
                    for (unsigned i = 0; i < 8u; ++i) {
                        const glm::vec3 c((i & 1u) != 0u ? local.max.x : local.min.x,
                                          (i & 2u) != 0u ? local.max.y : local.min.y,
                                          (i & 4u) != 0u ? local.max.z : local.min.z);
                        const glm::dvec3 w = wp + glm::dvec3(glm::mat3(m) * c);
                        mn = glm::min(mn, w);
                        mx = glm::max(mx, w);
                    }
                    // The 12 edges of the world-space box.
                    const glm::vec4 boxColor(1.0f, 0.85f, 0.2f, 1.0f);
                    const auto corner = [&](unsigned i) {
                        return glm::dvec3((i & 1u) != 0u ? mx.x : mn.x,
                                          (i & 2u) != 0u ? mx.y : mn.y,
                                          (i & 4u) != 0u ? mx.z : mn.z);
                    };
                    for (unsigned a = 0; a < 8u; ++a) {
                        for (unsigned bit = 1u; bit < 8u; bit <<= 1u) {
                            if ((a & bit) != 0u) {
                                continue;
                            }
                            const unsigned b = a | bit;
                            dd.addLine(corner(a), corner(b), boxColor);
                        }
                    }
                }
            }
        }
    }
    m_extractor.extract(scene, m_world);
    m_renderer->renderFrame(m_world, m_viewportTarget.get());
}

std::optional<PickHit> EditorUi::pickAt(const glm::vec2& viewportPixel)
{
    Scene& scene = m_ctx.activeScene();
    scene.updateTransforms();
    const Ray ray =
        screenRay(m_viewCamera, viewportPixel,
                  glm::vec2(static_cast<float>(m_targetW), static_cast<float>(m_targetH)));
    return pickEntity(scene, ray, m_pickGeometry);
}

void EditorUi::focusSelection()
{
    const auto sel = m_ctx.primarySelection();
    if (!sel) {
        return;
    }
    const Entity e = m_ctx.findEntity(*sel);
    if (!e.isValid()) {
        return;
    }
    Scene& scene = m_ctx.activeScene();
    scene.updateTransforms();
    double radius = 1.0;
    if (const auto* r = scene.ecs().tryGetComponent<render::RenderableComponent>(e);
        r != nullptr && r->mesh) {
        const glm::vec3 s = scene.transform(e)->scale();
        radius = static_cast<double>(r->mesh->boundingRadius() * std::max({s.x, s.y, s.z}));
    }
    m_camera.focus(scene.worldPosition(e), radius);
}

// ===========================================================================
// ImGui frame
// ===========================================================================

void EditorUi::drawFrame(float deltaSeconds)
{
    m_imgui.makeCurrent();
    m_fpsSmoothed = m_fpsSmoothed * 0.95f + (1.0f / std::max(deltaSeconds, 1e-4f)) * 0.05f;
    const ImGuiViewport* mainVp = ImGui::GetMainViewport();

    drawMenuBar();
    const ImGuiID dockspace = ImGui::DockSpaceOverViewport(0, mainVp);
    if (!m_layoutBuilt) {
        if (ImGui::DockBuilderGetNode(dockspace) == nullptr ||
            ImGui::DockBuilderGetNode(dockspace)->IsLeafNode()) {
            buildDefaultLayout(dockspace);
        }
        m_layoutBuilt = true;
    }
    handleShortcuts();
    drawViewport(deltaSeconds);
    drawHierarchy();
    drawInspector();
    drawAssetBrowser();
    drawConsole();
    drawStatusBar();
    drawPopups();
}

void EditorUi::buildDefaultLayout(unsigned int dockspaceId)
{
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::DockBuilderRemoveNode(dockspaceId);
    ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspaceId, vp->WorkSize);
    ImGuiID main = dockspaceId;
    const ImGuiID left = ImGui::DockBuilderSplitNode(main, ImGuiDir_Left, 0.20f, nullptr, &main);
    const ImGuiID right = ImGui::DockBuilderSplitNode(main, ImGuiDir_Right, 0.27f, nullptr, &main);
    const ImGuiID bottom = ImGui::DockBuilderSplitNode(main, ImGuiDir_Down, 0.28f, nullptr, &main);
    ImGui::DockBuilderDockWindow("Viewport", main);
    ImGui::DockBuilderDockWindow("Hierarchy", left);
    ImGui::DockBuilderDockWindow("Inspector", right);
    ImGui::DockBuilderDockWindow("Assets", bottom);
    ImGui::DockBuilderDockWindow("Console", bottom);
    ImGui::DockBuilderFinish(dockspaceId);
}

void EditorUi::drawMenuBar()
{
    if (!ImGui::BeginMainMenuBar()) {
        return;
    }
    std::string err;
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("New Level...")) {
            m_openNewDoc = true;
            m_newDocKind = 0;
        }
        if (ImGui::MenuItem("New Prefab...")) {
            m_openNewDoc = true;
            m_newDocKind = 1;
        }
        if (ImGui::MenuItem("Save", "Ctrl+S", false, !m_ctx.isPlaying())) {
            if (m_ctx.documentPath().empty()) {
                m_openSaveAs = true;
            } else {
                reportResult(m_ctx.saveDocument(&err), err, "save");
            }
        }
        if (ImGui::MenuItem("Save As...", nullptr, false, !m_ctx.isPlaying())) {
            m_openSaveAs = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Cook Project")) {
            const auto s = m_ctx.cook();
            log(s.success
                    ? "cooked " + std::to_string(s.cookedAssets) + " asset(s)"
                    : "! cook failed: " + (s.errors.empty() ? std::string() : s.errors.front()));
        }
        ImGui::MenuItem("Auto-cook on save", nullptr, &m_autoCook);
        ImGui::Separator();
        if (ImGui::MenuItem("Quit")) {
            m_quit = true;
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        const bool idle = !m_ctx.isPlaying();
        if (ImGui::MenuItem("Undo", "Ctrl+Z", false, idle && m_ctx.commands().canUndo())) {
            reportResult(m_ctx.undo(&err), err, "undo");
        }
        if (ImGui::MenuItem("Redo", "Ctrl+Y", false, idle && m_ctx.commands().canRedo())) {
            reportResult(m_ctx.redo(&err), err, "redo");
        }
        ImGui::Separator();
        const bool hasSel = !m_ctx.selection().empty();
        if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, idle && hasSel)) {
            reportResult(m_ctx.duplicateEntities(m_ctx.selection(), nullptr, &err), err,
                         "duplicate");
        }
        if (ImGui::MenuItem("Delete", "Del", false, idle && hasSel)) {
            reportResult(m_ctx.deleteEntities(m_ctx.selection(), &err), err, "delete");
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Create")) {
        const IdPath parent = m_ctx.primarySelection().value_or(IdPath{});
        const auto create = [&](const char* name, const std::vector<std::string>& comps) {
            reportResult(m_ctx.createEntity(name, {}, comps, nullptr, &err), err, "create");
        };
        if (ImGui::MenuItem("Empty")) {
            create("Entity", {});
        }
        if (ImGui::MenuItem("Empty Child", nullptr, false, !parent.empty())) {
            reportResult(m_ctx.createEntity("Entity", parent, {}, nullptr, &err), err, "create");
        }
        if (ImGui::MenuItem("Point Light")) {
            create("Point Light", {"Light"});
        }
        if (ImGui::MenuItem("Directional Light")) {
            IdPath p;
            if (m_ctx.createEntity("Sun", {}, {"Light"}, &p, &err)) {
                m_ctx.setPropertyJson(p, "Light", "type", json::Value::string("Directional"), &err);
            }
        }
        if (ImGui::MenuItem("Camera")) {
            create("Camera", {"Camera"});
        }
        if (ImGui::MenuItem("Spawn Point")) {
            create("Spawn Point", {"SpawnPoint"});
        }
        if (ImGui::MenuItem("Trigger Volume")) {
            create("Trigger", {"TriggerVolume", "Collider"});
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        if (ImGui::MenuItem("Reset Layout")) {
            m_layoutBuilt = false;
        }
        ImGui::MenuItem("Renderer Stats", nullptr, &m_showStats);
        if (ImGui::MenuItem("Focus Selection", "F")) {
            focusSelection();
        }
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
}

void EditorUi::handleShortcuts()
{
    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput) {
        return;
    }
    std::string err;
    const bool idle = !m_ctx.isPlaying();
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Z, false) && idle) {
        reportResult(m_ctx.undo(&err), err, "undo");
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Y, false) && idle) {
        reportResult(m_ctx.redo(&err), err, "redo");
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false) && idle) {
        if (m_ctx.documentPath().empty()) {
            m_openSaveAs = true;
        } else {
            reportResult(m_ctx.saveDocument(&err), err, "save");
        }
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false) && idle &&
        !m_ctx.selection().empty()) {
        reportResult(m_ctx.duplicateEntities(m_ctx.selection(), nullptr, &err), err, "duplicate");
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) && idle && !m_ctx.selection().empty()) {
        reportResult(m_ctx.deleteEntities(m_ctx.selection(), &err), err, "delete");
    }
}

void EditorUi::drawToolbar()
{
    const GizmoMode modes[3] = {GizmoMode::Translate, GizmoMode::Rotate, GizmoMode::Scale};
    const char* labels[3] = {"Move (W)", "Rotate (E)", "Scale (R)"};
    for (int i = 0; i < 3; ++i) {
        if (i > 0) {
            ImGui::SameLine();
        }
        const bool active = m_gizmo.mode() == modes[i];
        if (active) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        if (ImGui::Button(labels[i])) {
            m_gizmo.setMode(modes[i]);
        }
        if (active) {
            ImGui::PopStyleColor();
        }
    }
    ImGui::SameLine();
    bool local = m_gizmo.space() == GizmoSpace::Local;
    if (ImGui::Checkbox("Local", &local)) {
        m_gizmo.setSpace(local ? GizmoSpace::Local : GizmoSpace::World);
    }
    ImGui::SameLine();
    ImGui::Checkbox("Snap", &m_gizmo.snap().enabled);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(60);
    float step = static_cast<float>(m_gizmo.snap().translate);
    if (ImGui::DragFloat("##snapstep", &step, 0.05f, 0.01f, 100.0f, "%.2f")) {
        m_gizmo.snap().translate = static_cast<double>(step);
    }
    ImGui::SameLine();
    ImGui::Dummy(ImVec2(20, 0));
    ImGui::SameLine();
    std::string err;
    if (!m_ctx.isPlaying()) {
        if (ImGui::Button("Play")) {
            reportResult(m_ctx.beginPlay(&err), err, "play");
        }
    } else {
        if (ImGui::Button("Stop")) {
            m_ctx.endPlay();
        }
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.4f, 1.0f), "PLAYING %.1fs", m_ctx.playTime());
    }
}

void EditorUi::drawViewport(float dt)
{
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4, 4));
    const bool open = ImGui::Begin("Viewport");
    ImGui::PopStyleVar();
    if (!open) {
        ImGui::End();
        return;
    }
    drawToolbar();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const auto w = static_cast<std::uint32_t>(std::max(16.0f, avail.x));
    const auto h = static_cast<std::uint32_t>(std::max(16.0f, avail.y));
    ensureViewportTarget(w, h);
    const ImVec2 imageMin = ImGui::GetCursorScreenPos();
    // GL textures have a bottom-left origin: flip V.
    const ImVec2 imageSize(static_cast<float>(w), static_cast<float>(h));
    ImGui::Image(ImTextureRef(static_cast<ImTextureID>(m_viewportTexId)), imageSize, ImVec2(0, 1),
                 ImVec2(1, 0));
    // An invisible button over the image owns the mouse while any button is
    // held, so a drag in the viewport never turns into a window move/undock and
    // the viewport stays "hovered" for the whole drag.
    ImGui::SetCursorScreenPos(imageMin);
    ImGui::InvisibleButton("##viewport_input", imageSize,
                           imguiFlags(ImGuiButtonFlags_MouseButtonLeft,
                                      ImGuiButtonFlags_MouseButtonRight,
                                      ImGuiButtonFlags_MouseButtonMiddle));
    m_viewport.min = toGlm(imageMin);
    m_viewport.size = glm::vec2(imageSize.x, imageSize.y);
    m_viewport.hovered = ImGui::IsItemHovered() || ImGui::IsItemActive();

    // Asset drag-and-drop placement.
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kAssetPayload)) {
            AssetPayload ap{};
            std::memcpy(&ap, p->Data, sizeof(ap));
            const glm::vec2 local = toGlm(ImGui::GetIO().MousePos) - m_viewport.min;
            m_ctx.activeScene().updateTransforms();
            const glm::dvec3 at =
                placementPoint(m_ctx.activeScene(), screenRay(m_viewCamera, local, m_viewport.size),
                               m_pickGeometry);
            std::string err;
            reportResult(m_ctx.placeAsset(assets::AssetGuid{ap.hi, ap.lo}, at, nullptr, &err), err,
                         "place");
        }
        ImGui::EndDragDropTarget();
    }

    ImGuiIO& io = ImGui::GetIO();
    const glm::vec2 mouseLocal = toGlm(io.MousePos) - m_viewport.min;
    const bool flying = m_viewport.hovered && ImGui::IsMouseDown(ImGuiMouseButton_Right);
    if (flying) {
        m_camera.look(toGlm(io.MouseDelta));
        glm::vec3 move(0.0f);
        move.z += ImGui::IsKeyDown(ImGuiKey_W) ? 1.0f : 0.0f;
        move.z -= ImGui::IsKeyDown(ImGuiKey_S) ? 1.0f : 0.0f;
        move.x += ImGui::IsKeyDown(ImGuiKey_D) ? 1.0f : 0.0f;
        move.x -= ImGui::IsKeyDown(ImGuiKey_A) ? 1.0f : 0.0f;
        move.y += ImGui::IsKeyDown(ImGuiKey_E) ? 1.0f : 0.0f;
        move.y -= ImGui::IsKeyDown(ImGuiKey_Q) ? 1.0f : 0.0f;
        m_camera.fly(move, static_cast<double>(dt), io.KeyShift);
    } else if (m_viewport.hovered) {
        if (io.KeyAlt && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
            m_camera.orbit(toGlm(io.MouseDelta));
        } else if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
            m_camera.pan(toGlm(io.MouseDelta), m_viewport.size);
        }
        if (io.MouseWheel != 0.0f) {
            m_camera.dolly(io.MouseWheel);
        }
        if (!io.WantTextInput && !m_gizmo.dragging()) {
            if (ImGui::IsKeyPressed(ImGuiKey_W, false)) {
                m_gizmo.setMode(GizmoMode::Translate);
            } else if (ImGui::IsKeyPressed(ImGuiKey_E, false)) {
                m_gizmo.setMode(GizmoMode::Rotate);
            } else if (ImGui::IsKeyPressed(ImGuiKey_R, false)) {
                m_gizmo.setMode(GizmoMode::Scale);
            } else if (ImGui::IsKeyPressed(ImGuiKey_F, false)) {
                focusSelection();
            }
        }
    }

    // Gizmo for the primary selection.
    const IdPath selPath = m_ctx.primarySelection().value_or(IdPath{});
    const Entity selected = selPath.empty() ? Entity{} : m_ctx.findEntity(selPath);
    Scene& scene = m_ctx.activeScene();
    GizmoHandle hot = GizmoHandle::None;
    if (selected.isValid()) {
        scene.updateTransforms();
        const Transform* t = scene.transform(selected);
        GizmoTransform gt;
        gt.position = scene.worldPosition(selected);
        gt.rotation = t->rotation();
        gt.scale = t->scale();
        m_gizmo.update(m_viewCamera, m_viewport.size, gt);
        if (!m_gizmo.dragging() && m_viewport.hovered && !flying && !io.KeyAlt) {
            hot = m_gizmo.hitTest(mouseLocal);
        }
        const Ray ray = screenRay(m_viewCamera, mouseLocal, m_viewport.size);
        if (hot != GizmoHandle::None && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            if (m_gizmo.beginDrag(hot, ray, mouseLocal)) {
                m_gizmoMergeKey = m_nextMergeKey++;
            }
        }
        if (m_gizmo.dragging()) {
            if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                GizmoTransform out;
                if (m_gizmo.updateDrag(ray, mouseLocal, out)) {
                    // The gizmo works in world space; convert the position to
                    // the parent's space when the entity has a parent.
                    glm::dvec3 localPos = out.position;
                    const Hierarchy* hier = scene.ecs().tryGetComponent<Hierarchy>(selected);
                    if (hier != nullptr && hier->parent != kInvalidEntityIndex) {
                        const Entity parent = scene.ecs().findEntity(hier->parent);
                        const glm::dmat3 inv =
                            glm::inverse(glm::dmat3(glm::mat3(scene.worldMatrix(parent))));
                        localPos = inv * (out.position - scene.worldPosition(parent));
                    }
                    std::string err;
                    reportResult(m_ctx.setTransform(selPath, localPos, out.rotation, out.scale,
                                                    m_gizmoMergeKey, &err),
                                 err, "transform");
                }
            } else {
                m_gizmo.endDrag();
                m_ctx.commands().breakMerge();
            }
        }
        // Draw the gizmo over the viewport image.
        ImDrawList* dl = ImGui::GetWindowDrawList();
        for (const GizmoSegment& s : m_gizmo.segments()) {
            const bool active = s.handle == hot || s.handle == m_gizmo.activeHandle();
            dl->AddLine(toIm(m_viewport.min + s.a), toIm(m_viewport.min + s.b),
                        handleColor(s.handle, active), active ? 4.0f : 2.5f);
        }
    }

    // Click selection (when the click did not start a gizmo drag).
    if (m_viewport.hovered && !flying && !io.KeyAlt && hot == GizmoHandle::None &&
        !m_gizmo.dragging() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (const auto hit = pickAt(mouseLocal)) {
            if (io.KeyCtrl && m_ctx.isSelected(hit->path)) {
                m_ctx.deselect(hit->path);
            } else {
                m_ctx.select(hit->path, io.KeyCtrl);
            }
        } else if (!io.KeyCtrl) {
            m_ctx.clearSelection();
        }
    }

    if (m_showStats) {
        const auto& st = m_renderer->lastFrameStats();
        ImGui::SetCursorScreenPos(ImVec2(m_viewport.min.x + 8, m_viewport.min.y + 8));
        ImGui::Text("%.0f FPS | GPU %.2f ms | draws %u | tris %llu",
                    static_cast<double>(m_fpsSmoothed), st.totalGpuMs, st.totalDrawCalls,
                    static_cast<unsigned long long>(st.totalTriangles));
    }
    ImGui::End();
}

void EditorUi::drawHierarchyNode(const IdPath& path)
{
    const std::vector<IdPath> children = m_ctx.childrenOf(path);
    const bool owned = m_ctx.isPrefabOwned(path);
    const bool root = m_ctx.isPrefabInstanceRoot(path);
    ImGuiTreeNodeFlags flags =
        imguiFlags(ImGuiTreeNodeFlags_OpenOnArrow, ImGuiTreeNodeFlags_SpanAvailWidth,
                   ImGuiTreeNodeFlags_DefaultOpen);
    if (children.empty()) {
        flags = imguiFlags(flags, ImGuiTreeNodeFlags_Leaf);
    }
    if (m_ctx.isSelected(path)) {
        flags = imguiFlags(flags, ImGuiTreeNodeFlags_Selected);
    }
    const std::string label =
        (root ? "[P] " : "") + m_ctx.displayName(path) + "##" + scene::idPathToString(path);
    if (owned) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.75f, 1.0f, 1.0f));
    }
    const bool openNode = ImGui::TreeNodeEx(label.c_str(), flags);
    if (owned) {
        ImGui::PopStyleColor();
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) {
        const bool additive = ImGui::GetIO().KeyCtrl;
        if (additive && m_ctx.isSelected(path)) {
            m_ctx.deselect(path);
        } else {
            m_ctx.select(path, additive);
        }
    }
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        m_ctx.select(path);
        focusSelection();
    }
    if (ImGui::BeginDragDropSource()) {
        const EntityPayload p = toPayload(path);
        ImGui::SetDragDropPayload(kEntityPayload, &p, sizeof(p));
        ImGui::TextUnformatted(m_ctx.displayName(path).c_str());
        ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(kEntityPayload)) {
            EntityPayload p{};
            std::memcpy(&p, pl->Data, sizeof(p));
            std::string err;
            reportResult(m_ctx.reparentEntity(fromPayload(p), path, true, &err), err, "reparent");
        }
        ImGui::EndDragDropTarget();
    }
    if (ImGui::BeginPopupContextItem()) {
        std::string err;
        if (ImGui::MenuItem("Create Child")) {
            reportResult(m_ctx.createEntity("Entity", path, {}, nullptr, &err), err, "create");
        }
        if (ImGui::MenuItem("Rename")) {
            m_renaming = path;
            std::snprintf(m_renameBuffer, sizeof(m_renameBuffer), "%s",
                          m_ctx.displayName(path).c_str());
        }
        if (ImGui::MenuItem("Duplicate", nullptr, false, path.size() == 1u)) {
            reportResult(m_ctx.duplicateEntities({path}, nullptr, &err), err, "duplicate");
        }
        if (ImGui::MenuItem("Create Prefab...", nullptr, false, path.size() == 1u)) {
            m_prefabTarget = path;
            std::snprintf(m_pathBuffer, sizeof(m_pathBuffer), "prefabs/%s.prefab",
                          m_ctx.displayName(path).c_str());
            m_openMakePrefab = true;
        }
        if (ImGui::MenuItem("Unparent", nullptr, false, path.size() == 1u)) {
            reportResult(m_ctx.reparentEntity(path, {}, true, &err), err, "unparent");
        }
        if (ImGui::MenuItem("Delete")) {
            reportResult(m_ctx.deleteEntities({path}, &err), err, "delete");
        }
        ImGui::EndPopup();
    }
    if (openNode) {
        for (const IdPath& c : children) {
            drawHierarchyNode(c);
        }
        ImGui::TreePop();
    }
}

void EditorUi::drawHierarchy()
{
    if (!ImGui::Begin("Hierarchy")) {
        ImGui::End();
        return;
    }
    ImGui::TextDisabled("%s%s", m_ctx.documentName().c_str(), m_ctx.isDirty() ? " *" : "");
    ImGui::Separator();
    for (const IdPath& r : m_ctx.rootEntities()) {
        drawHierarchyNode(r);
    }
    // Drop on empty space: unparent.
    ImGui::Dummy(ImGui::GetContentRegionAvail());
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(kEntityPayload)) {
            EntityPayload p{};
            std::memcpy(&p, pl->Data, sizeof(p));
            std::string err;
            reportResult(m_ctx.reparentEntity(fromPayload(p), {}, true, &err), err, "unparent");
        }
        ImGui::EndDragDropTarget();
    }
    if (ImGui::BeginPopupContextWindow("hierarchy_bg", ImGuiPopupFlags_MouseButtonRight |
                                                           ImGuiPopupFlags_NoOpenOverItems)) {
        std::string err;
        if (ImGui::MenuItem("Create Empty")) {
            reportResult(m_ctx.createEntity("Entity", {}, {}, nullptr, &err), err, "create");
        }
        ImGui::EndPopup();
    }
    ImGui::End();
}

namespace
{

// One reflected property. Returns true and fills `value` when the user changed it.
bool propertyWidget(const scene::PropertyInfo& p, const scene::PropertyValue& current,
                    scene::PropertyValue& value, std::map<ImGuiID, glm::vec3>& eulerCache,
                    const assets::AssetDatabase* db)
{
    const char* label = p.meta.displayName.c_str();
    const float speed = p.meta.dragSpeed;
    const bool bounded = p.meta.maxValue > p.meta.minValue;
    const float lo = bounded ? p.meta.minValue : 0.0f;
    const float hi = bounded ? p.meta.maxValue : 0.0f;
    if (p.meta.readOnly) {
        ImGui::BeginDisabled();
    }
    bool changed = false;
    switch (p.type) {
    case scene::PropertyType::Bool: {
        bool v = std::get<bool>(current);
        changed = ImGui::Checkbox(label, &v);
        value = v;
        break;
    }
    case scene::PropertyType::Int32: {
        int v = std::get<std::int32_t>(current);
        changed = ImGui::DragInt(label, &v, 0.2f);
        value = static_cast<std::int32_t>(v);
        break;
    }
    case scene::PropertyType::UInt32: {
        std::uint32_t v = std::get<std::uint32_t>(current);
        changed = ImGui::DragScalar(label, ImGuiDataType_U32, &v, 0.2f);
        value = v;
        break;
    }
    case scene::PropertyType::UInt64: {
        std::uint64_t v = std::get<std::uint64_t>(current);
        changed = ImGui::InputScalar(label, ImGuiDataType_U64, &v);
        value = v;
        break;
    }
    case scene::PropertyType::Float: {
        float v = std::get<float>(current);
        if (p.meta.angleDegrees) {
            float deg = glm::degrees(v);
            changed =
                ImGui::DragFloat(label, &deg, 0.5f, glm::degrees(lo), glm::degrees(hi), "%.2f deg");
            v = glm::radians(deg);
        } else {
            changed = ImGui::DragFloat(label, &v, speed, lo, hi, "%.4g");
        }
        value = v;
        break;
    }
    case scene::PropertyType::Double: {
        double v = std::get<double>(current);
        changed =
            ImGui::DragScalar(label, ImGuiDataType_Double, &v, speed, nullptr, nullptr, "%.6g");
        value = v;
        break;
    }
    case scene::PropertyType::Vec2: {
        glm::vec2 v = std::get<glm::vec2>(current);
        changed = ImGui::DragFloat2(label, &v.x, speed);
        value = v;
        break;
    }
    case scene::PropertyType::Vec3: {
        glm::vec3 v = std::get<glm::vec3>(current);
        changed = p.meta.color
                      ? ImGui::ColorEdit3(label, &v.x,
                                          ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR)
                      : ImGui::DragFloat3(label, &v.x, speed, lo, hi, "%.4g");
        value = v;
        break;
    }
    case scene::PropertyType::Vec4: {
        glm::vec4 v = std::get<glm::vec4>(current);
        changed = p.meta.color ? ImGui::ColorEdit4(label, &v.x, ImGuiColorEditFlags_Float)
                               : ImGui::DragFloat4(label, &v.x, speed);
        value = v;
        break;
    }
    case scene::PropertyType::DVec3: {
        glm::dvec3 v = std::get<glm::dvec3>(current);
        const double s = static_cast<double>(speed);
        changed = ImGui::DragScalarN(label, ImGuiDataType_Double, &v.x, 3, static_cast<float>(s),
                                     nullptr, nullptr, "%.4f");
        value = v;
        break;
    }
    case scene::PropertyType::Quat: {
        // Edited as Euler degrees; the cache keeps the typed angles stable
        // while a field is being dragged (no quaternion round-trip jitter).
        const ImGuiID id = ImGui::GetID(label);
        const glm::quat q = std::get<glm::quat>(current);
        glm::vec3 euler = glm::degrees(glm::eulerAngles(q));
        const auto cached = eulerCache.find(id);
        if (cached != eulerCache.end() &&
            glm::length(glm::quat(glm::radians(cached->second)) * glm::vec3(1, 2, 3) -
                        q * glm::vec3(1, 2, 3)) < 1e-3f) {
            euler = cached->second;
        }
        changed = ImGui::DragFloat3(label, &euler.x, speed, 0.0f, 0.0f, "%.2f deg");
        if (changed) {
            eulerCache[id] = euler;
        }
        value = glm::normalize(glm::quat(glm::radians(euler)));
        break;
    }
    case scene::PropertyType::String: {
        char buf[512];
        std::snprintf(buf, sizeof(buf), "%s", std::get<std::string>(current).c_str());
        changed = ImGui::InputText(label, buf, sizeof(buf), ImGuiInputTextFlags_EnterReturnsTrue);
        if (!changed && ImGui::IsItemDeactivatedAfterEdit()) {
            changed = true;
        }
        value = std::string(buf);
        break;
    }
    case scene::PropertyType::AssetRef: {
        const assets::AssetGuid g = std::get<assets::AssetGuid>(current);
        std::string preview = "None";
        if (g.valid()) {
            const assets::AssetRecord* r = db != nullptr ? db->findByGuid(g) : nullptr;
            preview = r != nullptr ? r->logicalPath : g.toString();
        }
        value = g;
        if (ImGui::BeginCombo(label, preview.c_str())) {
            if (ImGui::Selectable("None", !g.valid())) {
                value = assets::AssetGuid::nil();
                changed = true;
            }
            if (db != nullptr) {
                for (const auto& [guid, rec] : db->records()) {
                    if (p.meta.assetType != assets::AssetType::Unknown &&
                        rec.meta.assetType != p.meta.assetType) {
                        continue;
                    }
                    if (ImGui::Selectable(rec.logicalPath.c_str(), guid == g)) {
                        value = guid;
                        changed = true;
                    }
                }
            }
            ImGui::EndCombo();
        }
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(kAssetPayload)) {
                AssetPayload ap{};
                std::memcpy(&ap, pl->Data, sizeof(ap));
                value = assets::AssetGuid{ap.hi, ap.lo};
                changed = true;
            }
            ImGui::EndDragDropTarget();
        }
        break;
    }
    case scene::PropertyType::AssetRefList: {
        std::vector<assets::AssetGuid> list = std::get<std::vector<assets::AssetGuid>>(current);
        ImGui::TextUnformatted(label);
        for (std::size_t i = 0; i < list.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            const assets::AssetRecord* r =
                (db != nullptr && list[i].valid()) ? db->findByGuid(list[i]) : nullptr;
            ImGui::BulletText("%s", r != nullptr
                                        ? r->logicalPath.c_str()
                                        : (list[i].valid() ? list[i].toString().c_str() : "None"));
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(kAssetPayload)) {
                    AssetPayload ap{};
                    std::memcpy(&ap, pl->Data, sizeof(ap));
                    list[i] = assets::AssetGuid{ap.hi, ap.lo};
                    changed = true;
                }
                ImGui::EndDragDropTarget();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) {
                list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
                changed = true;
                ImGui::PopID();
                break;
            }
            ImGui::PopID();
        }
        if (ImGui::SmallButton("+ slot")) {
            list.push_back(assets::AssetGuid::nil());
            changed = true;
        }
        value = list;
        break;
    }
    case scene::PropertyType::Enum: {
        int v = std::get<std::int32_t>(current);
        const auto& names = p.meta.enumNames;
        const char* preview = (v >= 0 && static_cast<std::size_t>(v) < names.size())
                                  ? names[static_cast<std::size_t>(v)].c_str()
                                  : "?";
        if (ImGui::BeginCombo(label, preview)) {
            for (std::size_t i = 0; i < names.size(); ++i) {
                if (ImGui::Selectable(names[i].c_str(), static_cast<int>(i) == v)) {
                    v = static_cast<int>(i);
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        value = static_cast<std::int32_t>(v);
        break;
    }
    }
    if (p.meta.readOnly) {
        ImGui::EndDisabled();
        return false;
    }
    if (!p.meta.tooltip.empty() && ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", p.meta.tooltip.c_str());
    }
    return changed;
}

} // namespace

void EditorUi::drawInspector()
{
    if (!ImGui::Begin("Inspector")) {
        ImGui::End();
        return;
    }
    const IdPath path = m_ctx.primarySelection().value_or(IdPath{});
    const Entity e = path.empty() ? Entity{} : m_ctx.findEntity(path);
    if (!e.isValid()) {
        ImGui::TextDisabled("Select an entity to inspect it.");
        ImGui::End();
        return;
    }
    ECSManager& ecs = m_ctx.activeScene().ecs();
    ImGui::Text("Entity %s", scene::idPathToString(path).c_str());
    if (m_ctx.isPrefabInstanceRoot(path)) {
        const auto* pi = ecs.tryGetComponent<PrefabInstanceComponent>(e);
        const assets::AssetRecord* r =
            pi != nullptr ? m_ctx.database().findByGuid(pi->prefab) : nullptr;
        ImGui::TextColored(ImVec4(0.55f, 0.75f, 1.0f, 1.0f), "Prefab instance of %s",
                           r != nullptr ? r->logicalPath.c_str() : "?");
    } else if (m_ctx.isPrefabOwned(path)) {
        ImGui::TextColored(ImVec4(0.55f, 0.75f, 1.0f, 1.0f),
                           "Part of a prefab instance: edits become overrides");
    }
    ImGui::Separator();

    static std::map<ImGuiID, glm::vec3> s_eulerCache;
    std::string removeType;
    for (const scene::ComponentTypeInfo* info : m_ctx.registry().sortedSerializableTypes()) {
        const void* c = info->getConst(ecs, e);
        if (c == nullptr) {
            continue;
        }
        ImGui::PushID(info->name.c_str());
        const bool open =
            ImGui::CollapsingHeader(info->displayName.c_str(), ImGuiTreeNodeFlags_DefaultOpen |
                                                                   ImGuiTreeNodeFlags_AllowOverlap);
        if (info->removable && info->name != "Name") {
            ImGui::SameLine(ImGui::GetContentRegionAvail().x - 10.0f);
            if (ImGui::SmallButton("x")) {
                removeType = info->name;
            }
        }
        if (open) {
            for (std::size_t i = 0; i < info->properties.size(); ++i) {
                const scene::PropertyInfo& p = info->properties[i];
                if (p.meta.hidden) {
                    continue;
                }
                const PropertyState state = m_ctx.propertyState(path, *info, i);
                const bool overridden = state == PropertyState::Overridden;
                if (overridden) {
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.78f, 0.35f, 1.0f));
                }
                ImGui::PushID(static_cast<int>(i));
                scene::PropertyValue value;
                const scene::PropertyValue current = p.get(c);
                const bool changed =
                    propertyWidget(p, current, value, s_eulerCache, &m_ctx.database());
                const ImGuiID itemId = ImGui::GetItemID();
                if (overridden) {
                    ImGui::PopStyleColor();
                }
                if (state == PropertyState::Overridden && ImGui::BeginPopupContextItem("ovr")) {
                    if (ImGui::MenuItem("Revert to prefab value")) {
                        std::string err;
                        reportResult(m_ctx.revertProperty(path, info->name, p.name, &err), err,
                                     "revert");
                    }
                    ImGui::EndPopup();
                }
                if (changed && !scene::valuesEqual(value, current)) {
                    std::string err;
                    const std::uint64_t key = (static_cast<std::uint64_t>(itemId) << 8u) | 1u;
                    reportResult(m_ctx.setProperty(path, info->name, p.name, value, &err, key), err,
                                 info->name + "." + p.name);
                }
                if (ImGui::IsItemDeactivatedAfterEdit()) {
                    m_ctx.commands().breakMerge();
                }
                ImGui::PopID();
            }
        }
        ImGui::PopID();
    }
    if (!removeType.empty()) {
        std::string err;
        reportResult(m_ctx.removeComponent(path, removeType, &err), err, "remove " + removeType);
    }
    ImGui::Separator();
    if (ImGui::BeginCombo("##addcomp", "Add Component")) {
        for (const scene::ComponentTypeInfo* info : m_ctx.registry().sortedSerializableTypes()) {
            if (!info->userAddable || info->has(ecs, e)) {
                continue;
            }
            const std::string item = info->category + " / " + info->displayName;
            if (ImGui::Selectable(item.c_str())) {
                std::string err;
                reportResult(m_ctx.addComponent(path, info->name, &err), err, "add " + info->name);
            }
        }
        ImGui::EndCombo();
    }
    ImGui::End();
}

void EditorUi::drawAssetBrowser()
{
    if (!ImGui::Begin("Assets")) {
        ImGui::End();
        return;
    }
    ImGui::SetNextItemWidth(220);
    ImGui::InputTextWithHint("##filter", "filter", m_assetFilter, sizeof(m_assetFilter));
    ImGui::SameLine();
    const char* types[] = {"All",     "Prefab", "Level",  "Model",    "Mesh", "Material",
                           "Texture", "Audio",  "Shader", "Skeleton", "Clip"};
    const assets::AssetType typeValues[] = {
        assets::AssetType::Unknown,  assets::AssetType::Prefab, assets::AssetType::Level,
        assets::AssetType::Scene,    assets::AssetType::Mesh,   assets::AssetType::Material,
        assets::AssetType::Texture,  assets::AssetType::Audio,  assets::AssetType::Shader,
        assets::AssetType::Skeleton, assets::AssetType::Clip};
    ImGui::SetNextItemWidth(110);
    ImGui::Combo("##type", &m_assetTypeFilter, types, IM_ARRAYSIZE(types));
    ImGui::SameLine();
    if (ImGui::Button("Cook")) {
        const auto s = m_ctx.cook();
        m_pickGeometry.invalidate();
        log(s.success ? "cooked " + std::to_string(s.cookedAssets) + " asset(s)" : "! cook failed");
    }
    ImGui::SameLine();
    if (ImGui::Button("Rescan")) {
        std::string err;
        reportResult(m_ctx.rescan(&err), err, "rescan");
    }
    const auto entries =
        listAssets(m_ctx.database(), m_assetFilter,
                   typeValues[std::clamp(m_assetTypeFilter, 0, IM_ARRAYSIZE(typeValues) - 1)]);
    if (ImGui::BeginTable("assets", 3,
                          imguiFlags(ImGuiTableFlags_RowBg, ImGuiTableFlags_ScrollY,
                                     ImGuiTableFlags_Resizable))) {
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 70.0f);
        ImGui::TableSetupColumn("Path");
        ImGui::TableSetupColumn("Cooked", ImGuiTableColumnFlags_WidthFixed, 55.0f);
        ImGui::TableHeadersRow();
        for (const AssetBrowserEntry& a : entries) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(typeLabel(a.type));
            ImGui::TableNextColumn();
            ImGui::PushID(a.logicalPath.c_str());
            ImGui::Selectable(a.logicalPath.c_str(), false,
                              ImGuiSelectableFlags_SpanAllColumns |
                                  ImGuiSelectableFlags_AllowDoubleClick);
            if (ImGui::BeginDragDropSource()) {
                const AssetPayload p{a.guid.hi, a.guid.lo};
                ImGui::SetDragDropPayload(kAssetPayload, &p, sizeof(p));
                ImGui::Text("%s %s", typeLabel(a.type), a.logicalPath.c_str());
                ImGui::EndDragDropSource();
            }
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                std::string err;
                if (a.openable) {
                    if (m_ctx.isDirty()) {
                        log("! save or discard the current document first (it has unsaved edits)");
                    } else {
                        reportResult(m_ctx.openDocument(a.logicalPath, &err), err, "open");
                    }
                } else if (a.placeable) {
                    reportResult(m_ctx.placeAsset(a.guid, m_camera.pivot(), nullptr, &err), err,
                                 "place");
                }
            }
            if (ImGui::BeginPopupContextItem("asset_ctx")) {
                std::string err;
                if (a.placeable && ImGui::MenuItem("Place at view pivot")) {
                    reportResult(m_ctx.placeAsset(a.guid, m_camera.pivot(), nullptr, &err), err,
                                 "place");
                }
                if (a.openable && ImGui::MenuItem("Open")) {
                    reportResult(m_ctx.openDocument(a.logicalPath, &err), err, "open");
                }
                if (ImGui::MenuItem("Copy GUID")) {
                    ImGui::SetClipboardText(a.guid.toString().c_str());
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(a.cooked ? "yes" : "-");
        }
        ImGui::EndTable();
    }
    ImGui::End();
}

void EditorUi::drawConsole()
{
    if (!ImGui::Begin("Console")) {
        ImGui::End();
        return;
    }
    const float footer = ImGui::GetFrameHeightWithSpacing();
    if (ImGui::BeginChild("log", ImVec2(0, -footer), ImGuiChildFlags_None)) {
        std::lock_guard<std::mutex> lock(m_logMutex);
        for (const std::string& line : m_console) {
            const bool error = !line.empty() && line.front() == '!';
            if (error) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.4f, 1.0f));
            }
            ImGui::TextUnformatted(line.c_str());
            if (error) {
                ImGui::PopStyleColor();
            }
        }
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4.0f) {
            ImGui::SetScrollHereY(1.0f);
        }
    }
    ImGui::EndChild();
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##cmd", "command (help)", m_consoleInput, sizeof(m_consoleInput),
                                 ImGuiInputTextFlags_EnterReturnsTrue)) {
        runCommandLine(m_consoleInput);
        m_consoleInput[0] = '\0';
        ImGui::SetKeyboardFocusHere(-1);
    }
    ImGui::End();
}

void EditorUi::drawStatusBar()
{
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float h = ImGui::GetFrameHeight();
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x, vp->Pos.y + vp->Size.y - h));
    ImGui::SetNextWindowSize(ImVec2(vp->Size.x, h));
    const ImGuiWindowFlags flags = imguiFlags(
        ImGuiWindowFlags_NoDecoration, ImGuiWindowFlags_NoMove, ImGuiWindowFlags_NoSavedSettings,
        ImGuiWindowFlags_NoDocking, ImGuiWindowFlags_NoFocusOnAppearing, ImGuiWindowFlags_NoNav);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 2));
    if (ImGui::Begin("##status", nullptr, flags)) {
        ImGui::Text("%s %s%s | %zu entities | undo %zu/%zu | %s | %.0f FPS",
                    m_ctx.documentKind() == scene::DocumentKind::Prefab ? "Prefab" : "Level",
                    m_ctx.documentName().c_str(), m_ctx.isDirty() ? " *" : "",
                    m_ctx.activeScene().entityCount(), m_ctx.commands().cursor(),
                    m_ctx.commands().size(), m_ctx.isPlaying() ? "PLAYING" : "editing",
                    static_cast<double>(m_fpsSmoothed));
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void EditorUi::drawPopups()
{
    std::string err;
    if (m_openSaveAs) {
        ImGui::OpenPopup("Save As");
        const std::string def = m_ctx.documentKind() == scene::DocumentKind::Prefab
                                    ? "prefabs/" + m_ctx.documentName() + ".prefab"
                                    : "levels/" + m_ctx.documentName() + ".level";
        std::snprintf(m_pathBuffer, sizeof(m_pathBuffer), "%s", def.c_str());
        m_openSaveAs = false;
    }
    if (ImGui::BeginPopupModal("Save As", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Path relative to the project:");
        ImGui::SetNextItemWidth(360);
        ImGui::InputText("##path", m_pathBuffer, sizeof(m_pathBuffer));
        if (ImGui::Button("Save")) {
            reportResult(m_ctx.saveDocumentAs(m_pathBuffer, &err), err, "save");
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (m_openMakePrefab) {
        ImGui::OpenPopup("Create Prefab");
        m_openMakePrefab = false;
    }
    if (ImGui::BeginPopupModal("Create Prefab", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Write the selection as a prefab and replace it with an instance:");
        ImGui::SetNextItemWidth(360);
        ImGui::InputText("##ppath", m_pathBuffer, sizeof(m_pathBuffer));
        if (ImGui::Button("Create")) {
            reportResult(m_ctx.createPrefabFromEntity(m_prefabTarget, m_pathBuffer, nullptr, &err),
                         err, "create prefab");
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (m_openNewDoc) {
        ImGui::OpenPopup("New Document");
        std::snprintf(m_pathBuffer, sizeof(m_pathBuffer), "%s",
                      m_newDocKind == 0 ? "NewLevel" : "NewPrefab");
        m_openNewDoc = false;
    }
    if (ImGui::BeginPopupModal("New Document", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (m_ctx.isDirty()) {
            ImGui::TextColored(ImVec4(1, 0.6f, 0.3f, 1), "Unsaved edits to %s will be lost.",
                               m_ctx.documentName().c_str());
        }
        ImGui::InputText("Name", m_pathBuffer, sizeof(m_pathBuffer));
        if (ImGui::Button("Create")) {
            m_ctx.newDocument(m_newDocKind == 0 ? scene::DocumentKind::Level
                                                : scene::DocumentKind::Prefab,
                              m_pathBuffer);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (!m_renaming.empty()) {
        ImGui::OpenPopup("Rename Entity");
    }
    if (ImGui::BeginPopupModal("Rename Entity", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (ImGui::InputText("##name", m_renameBuffer, sizeof(m_renameBuffer),
                             ImGuiInputTextFlags_EnterReturnsTrue) ||
            ImGui::Button("OK")) {
            reportResult(m_ctx.renameEntity(m_renaming, m_renameBuffer, &err), err, "rename");
            m_renaming.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            m_renaming.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

} // namespace ge::editor
