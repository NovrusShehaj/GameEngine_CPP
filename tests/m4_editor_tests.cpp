// tests/m4_editor_tests.cpp
// M4-05 editor core: a level built entirely through editor operations round-trips
// save/load bit-identically (M4 exit gate); undo/redo; dirty tracking; prefab
// overrides and revert; reparenting; play-in-editor isolation; picking; gizmo
// math; camera; asset browser; source watcher; command budget.
#include "testing_framework.h"

#include "assets/asset_system.h"
#include "core/Transform.h"
#include "editor/editor_context.h"
#include "editor/editor_script.h"
#include "editor/editor_tools.h"
#include "editor/gizmo.h"
#include "editor/picking.h"
#include "rhi/rhi_device.h"
#include "scene/cooked_scene.h"

#include <glm/gtc/quaternion.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <thread>

#ifdef _WIN32
#include <process.h>
#define GE_PID _getpid()
#else
#include <unistd.h>
#define GE_PID getpid()
#endif

using namespace ge;
using namespace ge::editor;

namespace
{

struct Project {
    std::filesystem::path root;
    explicit Project(const std::string& tag)
    {
        root = std::filesystem::temp_directory_path() /
               ("ge_m4_editor_" + tag + "_" + std::to_string(GE_PID));
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
        std::filesystem::create_directories(root / "meshes", ec);
        std::filesystem::create_directories(root / "models", ec);
        // A cube mesh and a one-triangle glTF model.
        std::ofstream(root / "meshes/crate.obj")
            << "v -0.5 -0.5 -0.5\nv 0.5 -0.5 -0.5\nv 0.5 0.5 -0.5\nv -0.5 0.5 -0.5\n"
               "v -0.5 -0.5 0.5\nv 0.5 -0.5 0.5\nv 0.5 0.5 0.5\nv -0.5 0.5 0.5\n"
               "f 1 3 2\nf 1 4 3\nf 5 6 7\nf 5 7 8\nf 1 5 8\nf 1 8 4\nf 2 3 7\nf 2 7 6\n"
               "f 1 2 6\nf 1 6 5\nf 4 8 7\nf 4 7 3\n";
        std::filesystem::copy_file(std::filesystem::path(GE_SOURCE_ROOT_DIR) /
                                       "tests/fixtures/legacy_v1/src/models/tri_lamp.gltf",
                                   root / "models/tri.gltf", ec);
    }
    ~Project()
    {
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
    Project(const Project&) = delete;
    Project& operator=(const Project&) = delete;
    Project(Project&&) = delete;
    Project& operator=(Project&&) = delete;

    std::string read(const std::string& rel) const
    {
        std::ifstream f(root / rel, std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        return ss.str();
    }
};

bool run(EditorScript& script, const std::string& line, std::string* out = nullptr)
{
    std::string o;
    const bool ok = script.executeLine(line, o);
    if (!ok) {
        std::printf("  script failed: %s -> %s\n", line.c_str(), o.c_str());
    }
    if (out != nullptr) {
        *out = o;
    }
    return ok;
}

std::unique_ptr<EditorContext> openProject(const Project& p)
{
    EditorConfig cfg;
    cfg.projectRoot = p.root;
    auto ctx = std::make_unique<EditorContext>(cfg);
    std::string err;
    REQUIRE(ctx->openProject(&err));
    const cook::CookSummary s = ctx->cook();
    REQUIRE(s.success);
    return ctx;
}

} // namespace

// ===========================================================================
// Exit gate: a level built entirely in the editor
// ===========================================================================

TEST_CASE("m4-05 exit gate: a level built entirely in the editor saves and reloads bit-identically")
{
    Project project("gate");
    auto ctx = openProject(project);
    EditorScript script(*ctx);
    const std::string meshGuid = ctx->resolveAsset("meshes/crate.obj").toString();
    REQUIRE(!meshGuid.empty());

    // --- A prefab authored in the editor.
    REQUIRE(run(script, "new_prefab Crate"));
    REQUIRE(run(script, "create Crate with=MeshRenderer,Collider"));
    REQUIRE(run(script, "set 1 MeshRenderer.mesh \"" + meshGuid + "\""));
    REQUIRE(run(script, "create Lid parent=1 with=Rotator"));
    REQUIRE(run(script, "set 2 Transform.position [0, 0.5, 0]"));
    REQUIRE(run(script, "set 2 Rotator.degreesPerSecond 90"));
    REQUIRE(run(script, "save prefabs/crate.prefab"));

    // --- A nested prefab: two crate instances, one override on the inner lid.
    REQUIRE(run(script, "new_prefab Stack"));
    REQUIRE(run(script, "create Stack"));
    REQUIRE(run(script, "instantiate prefabs/crate.prefab parent=1 at=0,0,0"));
    REQUIRE(run(script, "instantiate prefabs/crate.prefab parent=1 at=0,1,0"));
    REQUIRE(script.last() == IdPath{3});
    REQUIRE(run(script, "set 3/2 Name.value \"Top Lid\""));
    REQUIRE(run(script, "save prefabs/stack.prefab"));

    // --- The level.
    REQUIRE(run(script, "new_level Arena"));
    REQUIRE(run(script, "create Sun with=Light"));
    REQUIRE(run(script, "set 1 Light.type \"Directional\""));
    REQUIRE(run(script, "set 1 Light.intensity 3.75"));
    REQUIRE(run(script, "create Floor with=MeshRenderer,Collider,NavArea"));
    REQUIRE(run(script, "set 2 MeshRenderer.mesh \"" + meshGuid + "\""));
    REQUIRE(run(script, "set 2 Transform.scale [20, 0.2, 20]"));
    REQUIRE(run(script, "set 2 Collider.shape \"TriangleMesh\""));
    REQUIRE(run(script, "instantiate prefabs/stack.prefab at=5,0,5"));
    const IdPath stack = script.last();
    // Override inside the nested instance, two levels deep.
    REQUIRE(run(script, "set " + scene::idPathToString(stack) + "/3/2 Name.value \"Level Lid\""));
    REQUIRE(
        run(script, "set " + scene::idPathToString(stack) + "/2 Transform.position [0.25, 0, 0]"));
    REQUIRE(run(script, "place models/tri.gltf at=-4,0,0"));
    const IdPath model = script.last();
    REQUIRE(run(script, "create Spawn with=SpawnPoint"));
    const IdPath spawn = script.last();
    REQUIRE(run(script, "set " + scene::idPathToString(spawn) + " SpawnPoint.team 2"));
    REQUIRE(
        run(script, "set " + scene::idPathToString(spawn) + " Transform.position [1, 0, -7.5]"));
    REQUIRE(run(script, "make_prefab " + scene::idPathToString(spawn) + " prefabs/spawn.prefab"));
    REQUIRE(run(script, "duplicate " + scene::idPathToString(spawn)));
    const IdPath copy = script.last();
    REQUIRE(
        run(script, "set " + scene::idPathToString(copy) + " Transform.position [-1, 0, -7.5]"));
    REQUIRE(run(script, "delete " + scene::idPathToString(copy)));
    REQUIRE(run(script, "undo")); // the copy comes back
    REQUIRE(run(script, "parent " + scene::idPathToString(model) + " 2"));
    REQUIRE(run(script, "rename " + scene::idPathToString(model) + " TriModel"));
    REQUIRE(run(script, "assert_dirty 1"));
    REQUIRE(run(script, "save levels/arena.level"));
    REQUIRE(run(script, "assert_dirty 0"));

    // Load the saved level and save it again: identical bytes.
    REQUIRE(run(script, "open levels/arena.level"));
    REQUIRE(run(script, "assert_dirty 0"));
    REQUIRE(run(script, "save levels/arena_resaved.level"));
    REQUIRE(run(script, "assert_file_eq levels/arena.level levels/arena_resaved.level"));

    const std::string saved = project.read("levels/arena.level");
    CHECK(!saved.empty());
    CHECK(saved == project.read("levels/arena_resaved.level"));
    CHECK(saved.find("\"Level Lid\"") != std::string::npos);
    CHECK(saved.find("\"Top Lid\"") == std::string::npos); // prefab value, not an override

    // A fresh editor (new process state) reproduces the bytes too.
    EditorConfig cfg;
    cfg.projectRoot = project.root;
    EditorContext fresh(cfg);
    REQUIRE(fresh.openProject());
    REQUIRE(fresh.openDocument("levels/arena.level"));
    CHECK(fresh.documentText() == saved);
    REQUIRE(run(script, "assert_count 10")); // sun, floor, stack (1 + 2 x 2), model, 2 spawns

    // The editor-built level cooks and loads in the runtime. Headless builds have
    // no RHI device, so the asset system is constructed without one; the load
    // path (cook cache -> cooked level -> entities) is identical either way.
    REQUIRE(fresh.cook().success);
#if defined(GE_HEADLESS) && GE_HEADLESS
    assets::AssetSystem sys;
#else
    auto device = rhi::createMockDevice();
    assets::AssetSystem sys(*device);
#endif
    REQUIRE(sys.setCookCacheRoot(fresh.config().cacheRoot));
    assets::LevelHandle lvl = sys.loadLevel("levels/arena.level");
    REQUIRE(lvl.isReady());
    const std::shared_ptr<assets::CookedLevelData> level = lvl.get();
    REQUIRE(level != nullptr);
    ECSManager ecs;
    Scene scene(ecs);
    const auto inst =
        scene::instantiateCookedEntities(level->entities, scene, scene::defaultComponentRegistry());
    REQUIRE(inst.ok);
    CHECK(ecs.entityCount() == 10u);
    CHECK(level->collisionShapes.size() == 3u); // floor mesh + two crate boxes
}

TEST_CASE("m4-05 undo and redo restore the exact document text at every step")
{
    Project project("undo");
    auto ctx = openProject(project);
    EditorScript script(*ctx);
    ctx->newDocument(scene::DocumentKind::Level, "U");
    const std::vector<std::string> steps = {
        "create A with=Light",
        "create B parent=1",
        "set 2 Transform.position [1, 2, 3]",
        "add 2 Rotator",
        "set 2 Rotator.degreesPerSecond 12.5",
        "create C",
        "parent 3 2",
        "duplicate 1",
        "remove 2 Rotator",
        "delete 1",
    };
    std::vector<std::string> texts{ctx->documentText()};
    for (const std::string& s : steps) {
        REQUIRE(run(script, s));
        texts.push_back(ctx->documentText());
    }
    for (std::size_t i = steps.size(); i-- > 0;) {
        REQUIRE(ctx->undo());
        CHECK(ctx->documentText() == texts[i]);
    }
    CHECK(!ctx->undo()); // nothing left
    for (std::size_t i = 1; i <= steps.size(); ++i) {
        REQUIRE(ctx->redo());
        CHECK(ctx->documentText() == texts[i]);
    }
    CHECK(!ctx->redo());
}

TEST_CASE("m4-05 dirty tracking, drag merging and the command budget")
{
    Project project("dirty");
    auto ctx = openProject(project);
    ctx->newDocument(scene::DocumentKind::Level, "D");
    CHECK(!ctx->isDirty());
    IdPath e;
    REQUIRE(ctx->createEntity("E", {}, {}, &e));
    CHECK(ctx->isDirty());
    REQUIRE(ctx->saveDocumentAs("levels/d.level"));
    CHECK(!ctx->isDirty());

    // A drag: 30 position updates with one merge key are one undo step.
    const std::size_t before = ctx->commands().size();
    for (int i = 1; i <= 30; ++i) {
        REQUIRE(ctx->setProperty(e, "Transform", "position",
                                 scene::PropertyValue(glm::dvec3(0.1 * i, 0.0, 0.0)), nullptr,
                                 77u));
    }
    ctx->commands().breakMerge();
    CHECK(ctx->commands().size() == before + 1u);
    CHECK(ctx->isDirty());
    REQUIRE(ctx->undo());
    CHECK(!ctx->isDirty()); // back at the saved state
    scene::PropertyValue v;
    REQUIRE(ctx->getProperty(e, "Transform", "position", v));
    CHECK(std::get<glm::dvec3>(v) == glm::dvec3(0.0));
    REQUIRE(ctx->redo());
    REQUIRE(ctx->getProperty(e, "Transform", "position", v));
    CHECK(std::abs(std::get<glm::dvec3>(v).x - 3.0) < 1e-12);

    // Setting an identical value records nothing.
    const std::size_t n = ctx->commands().size();
    REQUIRE(ctx->setProperty(e, "Transform", "position", v));
    CHECK(ctx->commands().size() == n);

    // Budget: only the newest commands are kept.
    CommandStack small(3);
    for (int i = 0; i < 5; ++i) {
        REQUIRE(small.execute(std::make_unique<SetPropertyCommand>(
                                  e, "Transform", 0, scene::PropertyValue(glm::dvec3(i)),
                                  scene::PropertyValue(glm::dvec3(i + 1)), 0u),
                              *ctx, nullptr));
    }
    CHECK(small.size() == 3u);
    CHECK(small.canUndo());
    REQUIRE(small.undo(*ctx));
    REQUIRE(small.undo(*ctx));
    REQUIRE(small.undo(*ctx));
    CHECK(!small.canUndo());
    CHECK(small.stateId() != 0u); // the dropped history is still a distinct state
}

TEST_CASE("m4-05 prefab override state, revert, and self-containment refusal")
{
    Project project("overrides");
    auto ctx = openProject(project);
    EditorScript script(*ctx);
    REQUIRE(run(script, "new_prefab Box"));
    REQUIRE(run(script, "create Box with=Light"));
    REQUIRE(run(script, "set 1 Light.intensity 2"));
    REQUIRE(run(script, "save prefabs/box.prefab"));
    // A prefab may not contain itself, directly or through another prefab.
    std::string out;
    CHECK(!script.executeLine("instantiate prefabs/box.prefab", out));
    CHECK(out.find("contain itself") != std::string::npos);

    REQUIRE(run(script, "new_level L"));
    REQUIRE(run(script, "instantiate prefabs/box.prefab at=0,0,0"));
    const scene::ComponentTypeInfo& light = *ctx->registry().find("Light");
    const std::size_t intensity = light.propertyIndex("intensity");
    CHECK(ctx->isPrefabInstanceRoot({1}));
    CHECK(ctx->isPrefabOwned({1}));
    CHECK(ctx->propertyState({1}, light, intensity) == PropertyState::PrefabDefault);
    REQUIRE(run(script, "set 1 Light.intensity 9"));
    CHECK(ctx->propertyState({1}, light, intensity) == PropertyState::Overridden);
    REQUIRE(run(script, "add 1 Rotator"));
    CHECK(ctx->propertyState({1}, *ctx->registry().find("Rotator"), 0) == PropertyState::Added);
    REQUIRE(run(script, "revert 1 Light.intensity"));
    REQUIRE(run(script, "assert_eq 1 Light.intensity 2"));
    CHECK(ctx->propertyState({1}, light, intensity) == PropertyState::PrefabDefault);
    REQUIRE(run(script, "undo"));
    REQUIRE(run(script, "assert_eq 1 Light.intensity 9"));

    // Entities inside an instance cannot be reparented; the instance root can.
    REQUIRE(run(script, "create Holder"));
    CHECK(ctx->reparentEntity({1}, {2}, true));
}

TEST_CASE("m4-05 reparent keeps the world transform")
{
    Project project("reparent");
    auto ctx = openProject(project);
    ctx->newDocument(scene::DocumentKind::Level, "R");
    IdPath parent;
    IdPath child;
    REQUIRE(ctx->createEntity("Parent", {}, {}, &parent));
    REQUIRE(ctx->createEntity("Child", {}, {}, &child));
    REQUIRE(ctx->setTransform(parent, glm::dvec3(100000.0, 5.0, -3.0),
                              glm::angleAxis(glm::radians(90.0f), glm::vec3(0, 1, 0)),
                              glm::vec3(2.0f), 0));
    REQUIRE(ctx->setTransform(child, glm::dvec3(100004.0, 7.0, -3.0), glm::quat(1, 0, 0, 0),
                              glm::vec3(1.0f), 0));
    REQUIRE(ctx->reparentEntity(child, parent, true));
    Scene& s = ctx->editScene();
    s.updateTransforms();
    const glm::dvec3 world = s.worldPosition(ctx->findEntity(child));
    CHECK(glm::length(world - glm::dvec3(100004.0, 7.0, -3.0)) < 1e-4);
    const Transform* t = s.transform(ctx->findEntity(child));
    CHECK(std::abs(t->scale().x - 0.5f) < 1e-6f);
    // Cycles are refused.
    std::string err;
    CHECK(!ctx->reparentEntity(parent, child, true, &err));
}

TEST_CASE("m4-05 play-in-editor simulates a copy and leaves the edit scene untouched")
{
    Project project("play");
    auto ctx = openProject(project);
    EditorScript script(*ctx);
    REQUIRE(run(script, "new_level P"));
    REQUIRE(run(script, "create Spinner with=Rotator"));
    REQUIRE(run(script, "set 1 Rotator.degreesPerSecond 90"));
    REQUIRE(run(script, "create Cam with=Camera"));
    REQUIRE(run(script, "set 2 Transform.position [0, 2, 10]"));
    REQUIRE(run(script, "select 1"));
    const std::string before = ctx->documentText();
    const std::size_t undoDepth = ctx->commands().size();

    REQUIRE(run(script, "play"));
    CHECK(ctx->isPlaying());
    REQUIRE(run(script, "tick 1"));
    const glm::quat q = ctx->activeScene().transform(ctx->findEntity({1}))->rotation();
    CHECK(std::abs(std::abs(q.y) - std::sin(glm::radians(45.0f))) < 1e-3f); // 90 degrees about Y
    CHECK(ctx->activeScene().camera().position() == glm::dvec3(0, 2, 10));
    CHECK(ctx->isSelected({1}));
    std::string out;
    CHECK(!script.executeLine("create Nope", out));           // structural edits refused
    REQUIRE(run(script, "set 1 Rotator.degreesPerSecond 5")); // allowed, not recorded
    CHECK(ctx->commands().size() == undoDepth);
    REQUIRE(run(script, "stop"));
    CHECK(!ctx->isPlaying());
    CHECK(ctx->documentText() == before);
    REQUIRE(run(script, "assert_eq 1 Rotator.degreesPerSecond 90"));
    CHECK(ctx->isSelected({1}));
}

TEST_CASE("m4-05 viewport picking hits meshes, model nodes and icon entities")
{
    Project project("pick");
    auto ctx = openProject(project);
    const assets::AssetGuid mesh = ctx->resolveAsset("meshes/crate.obj");
    ctx->newDocument(scene::DocumentKind::Level, "Pick");
    IdPath cube;
    IdPath lamp;
    REQUIRE(ctx->createEntity("Cube", {}, {"MeshRenderer"}, &cube));
    REQUIRE(ctx->setProperty(cube, "MeshRenderer", "mesh", scene::PropertyValue(mesh)));
    REQUIRE(
        ctx->setTransform(cube, glm::dvec3(5, 0, 0), glm::quat(1, 0, 0, 0), glm::vec3(2.0f), 0));
    REQUIRE(ctx->createEntity("Lamp", {}, {"Light"}, &lamp));
    REQUIRE(
        ctx->setTransform(lamp, glm::dvec3(-5, 0, 0), glm::quat(1, 0, 0, 0), glm::vec3(1.0f), 0));
    Scene& s = ctx->editScene();
    s.updateTransforms();
    PickingGeometry geo(ctx->config().cacheRoot);

    Camera cam;
    cam.setPosition(glm::dvec3(0, 0, 20));
    cam.setTarget(glm::dvec3(0, 0, 0));
    cam.setViewportSize(800, 600);
    glm::vec2 px;
    REQUIRE(projectToScreen(cam, glm::dvec3(5, 0, 0), {800, 600}, px));
    Ray ray = screenRay(cam, px, {800, 600});
    auto hit = pickEntity(s, ray, geo);
    REQUIRE(hit.has_value());
    CHECK(hit->path == cube);
    // Front face of the 2x cube (z = 1) along the oblique ray towards (5, 0, 0).
    const double expected = 19.0 * glm::length(glm::dvec3(5.0, 0.0, -20.0)) / 20.0;
    CHECK(std::abs(hit->distance - expected) < 1e-3);
    // Just outside the scaled cube misses it.
    REQUIRE(projectToScreen(cam, glm::dvec3(6.2, 0, 1), {800, 600}, px));
    CHECK(!pickEntity(s, screenRay(cam, px, {800, 600}), geo).has_value());
    REQUIRE(projectToScreen(cam, glm::dvec3(-5, 0, 0), {800, 600}, px));
    hit = pickEntity(s, screenRay(cam, px, {800, 600}), geo);
    REQUIRE(hit.has_value());
    CHECK(hit->path == lamp);
    // Placement lands on the ground plane where nothing is hit.
    Camera top;
    top.setPosition(glm::dvec3(0, 10, 0.001));
    top.setTarget(glm::dvec3(0, 0, 0));
    top.setViewportSize(100, 100);
    const glm::dvec3 p = placementPoint(s, screenRay(top, {50, 50}, {100, 100}), geo);
    CHECK(std::abs(p.y) < 1e-6);
}

TEST_CASE("m4-05 gizmo drags translate, rotate and scale along the grabbed handle")
{
    Camera cam;
    cam.setPosition(glm::dvec3(0, 0, 10));
    cam.setTarget(glm::dvec3(0, 0, 0));
    cam.setViewportSize(800, 600);
    const glm::vec2 vp(800, 600);
    GizmoTransform t;
    t.position = glm::dvec3(0.0);

    Gizmo g;
    g.update(cam, vp, t);
    REQUIRE(g.visible());
    // The X arrow tip projects to the right of the origin.
    glm::vec2 xTip;
    REQUIRE(projectToScreen(cam, glm::dvec3(g.worldSize(), 0, 0), vp, xTip));
    CHECK(g.hitTest(xTip - glm::vec2(4, 0)) == GizmoHandle::X);
    CHECK(g.hitTest(g.originPixel()) == GizmoHandle::Center);
    CHECK(g.hitTest(glm::vec2(5, 5)) == GizmoHandle::None);

    // Drag X by 100 pixels: moves along +X only.
    REQUIRE(g.beginDrag(GizmoHandle::X, screenRay(cam, g.originPixel(), vp), g.originPixel()));
    GizmoTransform out;
    REQUIRE(g.updateDrag(screenRay(cam, g.originPixel() + glm::vec2(100, 30), vp),
                         g.originPixel() + glm::vec2(100, 30), out));
    CHECK(out.position.x > 0.5);
    CHECK(std::abs(out.position.y) < 1e-9 && std::abs(out.position.z) < 1e-9);
    g.snap().enabled = true;
    g.snap().translate = 1.0;
    REQUIRE(g.updateDrag(screenRay(cam, g.originPixel() + glm::vec2(100, 0), vp),
                         g.originPixel() + glm::vec2(100, 0), out));
    CHECK(out.position.x == std::round(out.position.x));
    g.endDrag();
    g.snap().enabled = false;

    // Rotate about Z (the ring facing the camera) by dragging a quarter turn.
    g.setMode(GizmoMode::Rotate);
    g.update(cam, vp, t);
    glm::vec2 right;
    glm::vec2 up;
    REQUIRE(projectToScreen(cam, glm::dvec3(g.worldSize(), 0, 0), vp, right));
    REQUIRE(projectToScreen(cam, glm::dvec3(0, g.worldSize(), 0), vp, up));
    CHECK(g.hitTest(right) == GizmoHandle::Z || g.hitTest(right) == GizmoHandle::Y);
    REQUIRE(g.beginDrag(GizmoHandle::Z, screenRay(cam, right, vp), right));
    REQUIRE(g.updateDrag(screenRay(cam, up, vp), up, out));
    const glm::vec3 rotatedX = out.rotation * glm::vec3(1, 0, 0);
    CHECK(glm::length(rotatedX - glm::vec3(0, 1, 0)) < 1e-3f);
    g.endDrag();

    // Scale X by dragging its handle to twice the distance.
    g.setMode(GizmoMode::Scale);
    g.update(cam, vp, t);
    glm::vec2 half;
    glm::vec2 full;
    REQUIRE(projectToScreen(cam, glm::dvec3(g.worldSize() * 0.5, 0, 0), vp, half));
    REQUIRE(projectToScreen(cam, glm::dvec3(g.worldSize(), 0, 0), vp, full));
    REQUIRE(g.beginDrag(GizmoHandle::X, screenRay(cam, half, vp), half));
    REQUIRE(g.updateDrag(screenRay(cam, full, vp), full, out));
    CHECK(std::abs(out.scale.x - 2.0f) < 1e-3f);
    CHECK(out.scale.y == 1.0f && out.scale.z == 1.0f);
}

TEST_CASE("m4-05 editor camera focus, orbit and dolly keep the pivot")
{
    EditorCamera cam;
    cam.focus(glm::dvec3(10, 0, 0), 2.0);
    const glm::dvec3 pivot = cam.pivot();
    CHECK(glm::length(pivot - glm::dvec3(10, 0, 0)) < 1e-9);
    cam.orbit(glm::vec2(120, 40));
    CHECK(glm::length(cam.pivot() - pivot) < 1e-6);
    cam.dolly(3.0f);
    CHECK(glm::length(cam.pivot() - pivot) < 1e-6);
    Camera c;
    cam.apply(c, glm::vec2(1920, 1080));
    CHECK(std::abs(c.aspectRatio - 1920.0f / 1080.0f) < 1e-5f);
}

TEST_CASE("m4-05 asset browser lists and filters project assets; watcher sees edits")
{
    Project project("browser");
    auto ctx = openProject(project);
    auto all = listAssets(ctx->database(), "");
    CHECK(all.size() == 2u);
    auto meshes = listAssets(ctx->database(), "CRATE");
    REQUIRE(meshes.size() == 1u);
    CHECK(meshes[0].type == assets::AssetType::Mesh && meshes[0].placeable && meshes[0].cooked);
    CHECK(listAssets(ctx->database(), "", assets::AssetType::Scene).size() == 1u);

    SourceWatcher w(project.root);
    CHECK(w.poll().empty());
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    std::ofstream(project.root / "meshes/crate.obj", std::ios::app) << "# edit\n";
    std::ofstream(project.root / "new.obj") << "v 0 0 0\n";
    std::filesystem::create_directories(project.root / ".gecache/ignored");
    std::ofstream(project.root / ".gecache/ignored/x.bin") << "x";
    auto changed = w.poll();
    std::sort(changed.begin(), changed.end());
    REQUIRE(changed.size() == 2u);
    CHECK(changed[0] == "meshes/crate.obj" && changed[1] == "new.obj");
    std::filesystem::remove(project.root / "new.obj");
    changed = w.poll();
    CHECK(changed.size() == 1u && changed[0] == "new.obj");
}
