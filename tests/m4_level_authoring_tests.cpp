// tests/m4_level_authoring_tests.cpp
// M4-06 level authoring: glTF custom properties -> entities/components, collision
// and nav-mesh bake hooks, level baking; M4-04 cooked prefab/level runtime path;
// cooked scene schema 1 -> 2 compatibility; M4-07 cooked mesh hardening.
#include "testing_framework.h"

#include "assets/asset_database.h"
#include "assets/asset_system.h"
#include "assets/cooked_formats.h"
#include "core/Scene.h"
#include "core/Transform.h"
#include "core/json.h"
#include "ecs/ECSManager.h"
#include "gecook/bake_hooks.h"
#include "gecook/cooker.h"
#include "rhi/rhi_device.h"
#include "scene/components.h"
#include "scene/cooked_scene.h"
#include "scene/model_instantiation.h"
#include "scene/reflection.h"
#include "scene/scene_document.h"
#include "scene/scene_serializer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#ifndef GE_SOURCE_ROOT_DIR
#define GE_SOURCE_ROOT_DIR "."
#endif

#ifdef _WIN32
#include <process.h>
#define GE_PID _getpid()
#else
#include <unistd.h>
#define GE_PID getpid()
#endif

using namespace ge;

namespace
{

struct TempDir {
    std::filesystem::path path;
    explicit TempDir(const std::string& tag)
    {
        path = std::filesystem::temp_directory_path() /
               ("ge_m4_authoring_" + tag + "_" + std::to_string(GE_PID));
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
    }
    ~TempDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;
};

void writeText(const std::filesystem::path& p, const std::string& text)
{
    std::filesystem::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << text;
}

std::vector<std::uint8_t> readBytes(const std::filesystem::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

std::string base64(const std::vector<std::uint8_t>& in)
{
    static const char* kTable = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    std::size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        const std::uint32_t v =
            (std::uint32_t{in[i]} << 16u) | (std::uint32_t{in[i + 1]} << 8u) | in[i + 2];
        out += kTable[(v >> 18u) & 63u];
        out += kTable[(v >> 12u) & 63u];
        out += kTable[(v >> 6u) & 63u];
        out += kTable[v & 63u];
    }
    if (i + 1 == in.size()) {
        const std::uint32_t v = std::uint32_t{in[i]} << 16u;
        out += kTable[(v >> 18u) & 63u];
        out += kTable[(v >> 12u) & 63u];
        out += "==";
    } else if (i + 2 == in.size()) {
        const std::uint32_t v = (std::uint32_t{in[i]} << 16u) | (std::uint32_t{in[i + 1]} << 8u);
        out += kTable[(v >> 18u) & 63u];
        out += kTable[(v >> 12u) & 63u];
        out += kTable[(v >> 6u) & 63u];
        out += '=';
    }
    return out;
}

struct GltfMesh {
    std::string name;
    std::vector<glm::vec3> positions;
    std::vector<std::uint16_t> indices;
};

struct GltfNode {
    std::string name;
    int mesh = -1;
    glm::vec3 translation{0.0f};
    std::vector<int> children;
    json::Value extras; // null = none
};

// Minimal glTF 2.0 writer (embedded base64 buffer) for authoring tests.
std::string buildGltf(const std::vector<GltfMesh>& meshes, const std::vector<GltfNode>& nodes,
                      const std::vector<int>& roots)
{
    std::vector<std::uint8_t> buffer;
    json::Value views = json::Value::array();
    json::Value accessors = json::Value::array();
    json::Value meshArr = json::Value::array();
    const auto addView = [&](const void* data, std::size_t bytes, int target) {
        while (buffer.size() % 4u != 0u) {
            buffer.push_back(0);
        }
        json::Value v = json::Value::object();
        v.set("buffer", json::Value::fromInt(0));
        v.set("byteOffset", json::Value::fromUInt(buffer.size()));
        v.set("byteLength", json::Value::fromUInt(bytes));
        v.set("target", json::Value::fromInt(target));
        const auto* b = static_cast<const std::uint8_t*>(data);
        buffer.insert(buffer.end(), b, b + bytes);
        views.push(std::move(v));
        return static_cast<std::int64_t>(views.size() - 1u);
    };
    for (const GltfMesh& m : meshes) {
        std::vector<glm::vec3> normals(m.positions.size(), glm::vec3(0, 1, 0));
        std::vector<glm::vec2> uvs;
        uvs.reserve(m.positions.size());
        for (const glm::vec3& p : m.positions) {
            uvs.emplace_back(p.x, p.z);
        }
        glm::vec3 mn(1e30f);
        glm::vec3 mx(-1e30f);
        for (const glm::vec3& p : m.positions) {
            mn = glm::min(mn, p);
            mx = glm::max(mx, p);
        }
        const auto acc = [&](std::int64_t view, int compType, std::size_t count, const char* type,
                             bool minmax) {
            json::Value a = json::Value::object();
            a.set("bufferView", json::Value::fromInt(view));
            a.set("componentType", json::Value::fromInt(compType));
            a.set("count", json::Value::fromUInt(count));
            a.set("type", json::Value::string(type));
            if (minmax) {
                json::Value lo = json::Value::array();
                json::Value hi = json::Value::array();
                for (int k = 0; k < 3; ++k) {
                    lo.push(json::Value::fromFloat(mn[k]));
                    hi.push(json::Value::fromFloat(mx[k]));
                }
                a.set("min", std::move(lo));
                a.set("max", std::move(hi));
            }
            accessors.push(std::move(a));
            return json::Value::fromUInt(accessors.size() - 1u);
        };
        json::Value attrs = json::Value::object();
        attrs.set("POSITION", acc(addView(m.positions.data(), m.positions.size() * 12u, 34962),
                                  5126, m.positions.size(), "VEC3", true));
        attrs.set("NORMAL", acc(addView(normals.data(), normals.size() * 12u, 34962), 5126,
                                normals.size(), "VEC3", false));
        attrs.set("TEXCOORD_0", acc(addView(uvs.data(), uvs.size() * 8u, 34962), 5126, uvs.size(),
                                    "VEC2", false));
        json::Value prim = json::Value::object();
        prim.set("attributes", std::move(attrs));
        prim.set("indices", acc(addView(m.indices.data(), m.indices.size() * 2u, 34963), 5123,
                                m.indices.size(), "SCALAR", false));
        json::Value prims = json::Value::array();
        prims.push(std::move(prim));
        json::Value mesh = json::Value::object();
        mesh.set("name", json::Value::string(m.name));
        mesh.set("primitives", std::move(prims));
        meshArr.push(std::move(mesh));
    }
    json::Value nodeArr = json::Value::array();
    for (const GltfNode& n : nodes) {
        json::Value o = json::Value::object();
        o.set("name", json::Value::string(n.name));
        if (n.mesh >= 0) {
            o.set("mesh", json::Value::fromInt(n.mesh));
        }
        json::Value t = json::Value::array();
        for (int k = 0; k < 3; ++k) {
            t.push(json::Value::fromFloat(n.translation[k]));
        }
        o.set("translation", std::move(t));
        if (!n.children.empty()) {
            json::Value c = json::Value::array();
            for (const int ch : n.children) {
                c.push(json::Value::fromInt(ch));
            }
            o.set("children", std::move(c));
        }
        if (!n.extras.isNull()) {
            o.set("extras", n.extras);
        }
        nodeArr.push(std::move(o));
    }
    json::Value scene = json::Value::object();
    json::Value rootArr = json::Value::array();
    for (const int r : roots) {
        rootArr.push(json::Value::fromInt(r));
    }
    scene.set("nodes", std::move(rootArr));
    json::Value scenes = json::Value::array();
    scenes.push(std::move(scene));
    json::Value buf = json::Value::object();
    buf.set("byteLength", json::Value::fromUInt(buffer.size()));
    buf.set("uri", json::Value::string("data:application/octet-stream;base64," + base64(buffer)));
    json::Value bufs = json::Value::array();
    bufs.push(std::move(buf));
    json::Value asset = json::Value::object();
    asset.set("version", json::Value::string("2.0"));
    asset.set("generator", json::Value::string("ge m4-06 test"));
    json::Value root = json::Value::object();
    root.set("asset", std::move(asset));
    root.set("scene", json::Value::fromInt(0));
    root.set("scenes", std::move(scenes));
    root.set("nodes", std::move(nodeArr));
    root.set("meshes", std::move(meshArr));
    root.set("buffers", std::move(bufs));
    root.set("bufferViews", std::move(views));
    root.set("accessors", std::move(accessors));
    return json::write(root);
}

GltfMesh quadMesh(float half)
{
    return GltfMesh{"Quad",
                    {{-half, 0, -half}, {half, 0, -half}, {half, 0, half}, {-half, 0, half}},
                    {0, 2, 1, 0, 3, 2}};
}

GltfMesh cubeMesh()
{
    GltfMesh m;
    m.name = "Cube";
    m.positions = {{-0.5f, -0.5f, -0.5f}, {0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, -0.5f},
                   {-0.5f, 0.5f, -0.5f},  {-0.5f, -0.5f, 0.5f}, {0.5f, -0.5f, 0.5f},
                   {0.5f, 0.5f, 0.5f},    {-0.5f, 0.5f, 0.5f}};
    m.indices = {0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7, 0, 4, 7, 0, 7, 3,
                 1, 2, 6, 1, 6, 5, 0, 1, 5, 0, 5, 4, 3, 7, 6, 3, 6, 2};
    return m;
}

// 70-degree ramp: walkable-flagged but too steep for a 45-degree agent.
GltfMesh steepRamp()
{
    const float h = std::tan(glm::radians(70.0f));
    return GltfMesh{"Ramp", {{0, 0, 0}, {1, h, 0}, {1, h, 1}, {0, 0, 1}}, {0, 2, 1, 0, 3, 2}};
}

json::Value extras(const std::string& jsonText)
{
    json::Value v;
    REQUIRE(json::parse(jsonText, v));
    return v;
}

cook::CookSummary cookTree(const std::filesystem::path& src, const std::filesystem::path& cache)
{
    cook::CookOptions opts;
    opts.sourceRoot = src;
    opts.outputCacheRoot = cache;
    const cook::CookSummary s = cook::AssetCooker::execute(opts);
    for (const std::string& e : s.errors) {
        std::printf("  cook error: %s\n", e.c_str());
    }
    return s;
}

template <typename T>
bool loadCooked(const std::filesystem::path& cache, const std::string& logical, T& out)
{
    assets::CookCache cc(cache);
    if (!cc.loadManifest()) {
        return false;
    }
    const assets::CookCacheEntry* e = cc.findByLogicalPath(logical);
    if (e == nullptr) {
        return false;
    }
    std::string err;
    const bool ok = T::deserialize(readBytes(cache / e->cookedRelativePath), out, &err);
    if (!ok) {
        std::printf("  decode %s failed: %s\n", logical.c_str(), err.c_str());
    }
    return ok;
}

const std::string kCratePrefab = R"({
  "format": "ge.prefab", "format_version": 2, "name": "Crate",
  "entities": [
    {"id": 1, "parent": [], "components": {
      "Name": {"$version": 1, "value": "Crate"},
      "Transform": {"$version": 1, "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]},
      "Rotator": {"$version": 1, "axis": [0, 1, 0], "degreesPerSecond": 90}}}
  ]
})";

// Writes the authoring glTF used by several tests into src/levels/arena.gltf.
void writeArenaGltf(const std::filesystem::path& src)
{
    std::vector<GltfMesh> meshes = {quadMesh(10.0f), cubeMesh(), steepRamp()};
    std::vector<GltfNode> nodes(6);
    nodes[0].name = "Arena";
    nodes[0].children = {1, 2, 3, 4, 5};
    nodes[1].name = "Floor";
    nodes[1].mesh = 0;
    nodes[1].extras = extras(
        R"({"ge_collider": "mesh", "ge_nav": "walkable", "ge_nav_area": 3, "artist_note": "x"})");
    nodes[2].name = "Spawn_Blue";
    nodes[2].translation = glm::vec3(4.0f, 0.0f, -2.0f);
    // Blender string property containing JSON (the add-on writes this form).
    nodes[2].extras =
        extras(R"({"ge_components": "{\"SpawnPoint\": {\"team\": 1, \"tag\": \"blue\"}}"})");
    nodes[3].name = "Crate_Spawner";
    nodes[3].mesh = 1;
    nodes[3].translation = glm::vec3(-3.0f, 0.5f, 1.0f);
    nodes[3].extras = extras(
        R"({"ge_collider": "box", "ge_collider_layer": 2, "ge_prefab": "../prefabs/crate.prefab",
            "ge_components": {"TriggerVolume": {"halfExtents": [1, 2, 3], "tag": "pickup"}}})");
    nodes[4].name = "CollisionProxy";
    nodes[4].mesh = 1;
    nodes[4].extras = extras(R"({"ge_hidden": 1, "ge_collider": "convex", "ge_static": false})");
    nodes[5].name = "Ramp";
    nodes[5].mesh = 2;
    nodes[5].translation = glm::vec3(20.0f, 0.0f, 0.0f);
    nodes[5].extras = extras(R"({"ge_nav": "walkable"})");
    writeText(src / "levels/arena.gltf", buildGltf(meshes, nodes, {0}));
    writeText(src / "prefabs/crate.prefab", kCratePrefab);
}

} // namespace

// ===========================================================================
// Bake hooks
// ===========================================================================

TEST_CASE("m4-06 default collision hook fits primitives and welds hull/mesh input")
{
    cook::DefaultCollisionBakeHook hook;
    const GltfMesh cube = cubeMesh();
    std::vector<std::uint32_t> idx(cube.indices.begin(), cube.indices.end());
    // Duplicate every vertex once to prove welding.
    std::vector<glm::vec3> pos = cube.positions;
    pos.insert(pos.end(), cube.positions.begin(), cube.positions.end());
    for (std::uint32_t& i : idx) {
        i += 8u; // reference the duplicates
    }
    idx.push_back(0);
    idx.push_back(0);
    idx.push_back(1); // degenerate
    cook::CollisionBakeInput in;
    in.sourceName = "cube";
    in.positions = pos;
    in.indices = idx;

    assets::CookedCollisionShape out;
    in.shape = ColliderShape::Box;
    REQUIRE(hook.bake(in, out, nullptr));
    CHECK(out.halfExtents == glm::vec3(0.5f));
    CHECK(out.center == glm::vec3(0.0f));
    in.shape = ColliderShape::Sphere;
    REQUIRE(hook.bake(in, out, nullptr));
    CHECK(std::abs(out.radius - std::sqrt(0.75f)) < 1e-5f);
    in.shape = ColliderShape::Capsule;
    REQUIRE(hook.bake(in, out, nullptr));
    CHECK(out.radius == 0.5f && out.halfHeight == 0.0f);
    in.shape = ColliderShape::ConvexHull;
    REQUIRE(hook.bake(in, out, nullptr));
    CHECK(out.points.size() == 8u);
    in.shape = ColliderShape::TriangleMesh;
    REQUIRE(hook.bake(in, out, nullptr));
    CHECK(out.points.size() == 8u);
    CHECK(out.indices.size() == 36u); // degenerate triangle dropped

    cook::CollisionBakeInput empty;
    empty.shape = ColliderShape::ConvexHull;
    std::string err;
    CHECK(!hook.bake(empty, out, &err));
    CHECK(err.find("geometry") != std::string::npos);
    empty.shape = ColliderShape::Box;
    empty.halfExtents = glm::vec3(2.0f, 3.0f, 4.0f);
    REQUIRE(hook.bake(empty, out, nullptr)); // authored primitive kept
    CHECK(out.halfExtents == glm::vec3(2.0f, 3.0f, 4.0f));
}

TEST_CASE("m4-06 default nav hook welds the soup and marks steep triangles unwalkable")
{
    cook::DefaultNavMeshBakeHook hook;
    const GltfMesh floor = quadMesh(1.0f);
    const GltfMesh ramp = steepRamp();
    std::vector<glm::vec3> v = floor.positions;
    std::vector<std::uint32_t> idx(floor.indices.begin(), floor.indices.end());
    for (const glm::vec3& p : ramp.positions) {
        v.push_back(p + glm::vec3(5, 0, 0));
    }
    for (const std::uint16_t i : ramp.indices) {
        idx.push_back(4u + i);
    }
    const std::vector<std::uint8_t> areas = {7, 7, 7, 7};
    cook::NavBakeInput in;
    in.vertices = v;
    in.indices = idx;
    in.triangleAreas = areas;
    assets::CookedNavSource out;
    REQUIRE(hook.bake(in, out, nullptr));
    REQUIRE(out.triangleAreas.size() == 4u);
    CHECK(out.triangleAreas[0] == 7 && out.triangleAreas[1] == 7);
    CHECK(out.triangleAreas[2] == 0 && out.triangleAreas[3] == 0); // 70 deg > 45 deg
    const std::vector<std::uint8_t> wrong = {1};
    in.triangleAreas = wrong;
    CHECK(!hook.bake(in, out, nullptr));
}

// ===========================================================================
// glTF custom properties -> cooked model authoring data
// ===========================================================================

TEST_CASE("m4-06 glTF ge_* custom properties cook into components, colliders and nav input")
{
    TempDir tmp("gltf");
    const auto src = tmp.path / "src";
    const auto cache = tmp.path / "cache";
    writeArenaGltf(src);
    const cook::CookSummary s = cookTree(src, cache);
    REQUIRE(s.success);

    assets::CookedSceneData model;
    REQUIRE(loadCooked(cache, "levels/arena.gltf", model));
    CHECK(model.sourceSchemaVersion == assets::kCookedSceneSchemaVersion);
    REQUIRE(model.nodes.size() == 6u);
    std::map<std::string, const assets::CookedSceneNode*> byName;
    for (const auto& n : model.nodes) {
        byName[n.name] = &n;
    }
    const auto* floor = byName["Floor"];
    const auto* spawn = byName["Spawn_Blue"];
    const auto* crate = byName["Crate_Spawner"];
    const auto* proxy = byName["CollisionProxy"];
    const auto* ramp = byName["Ramp"];
    REQUIRE(floor && spawn && crate && proxy && ramp);

    CHECK(floor->navArea == 1 && floor->navAreaId == 3);
    REQUIRE(floor->collisionShapeIndex >= 0);
    const auto& floorShape =
        model.collisionShapes[static_cast<std::size_t>(floor->collisionShapeIndex)];
    CHECK(floorShape.kind == static_cast<std::uint8_t>(ColliderShape::TriangleMesh));
    CHECK(floorShape.indices.size() == 6u);

    REQUIRE(spawn->components.size() == 1u);
    CHECK(spawn->components[0].type == "SpawnPoint");
    CHECK(spawn->collisionShapeIndex == -1);

    REQUIRE(crate->collisionShapeIndex >= 0);
    const auto& box = model.collisionShapes[static_cast<std::size_t>(crate->collisionShapeIndex)];
    CHECK(box.kind == static_cast<std::uint8_t>(ColliderShape::Box));
    CHECK(box.layer == 2u);
    CHECK(std::abs(box.halfExtents.x - 0.5f) < 1e-4f);
    CHECK(crate->prefabGuid.valid());
    CHECK(crate->components.size() == 1u && crate->components[0].type == "TriggerVolume");

    CHECK(proxy->editorOnly);
    const auto& hull = model.collisionShapes[static_cast<std::size_t>(proxy->collisionShapeIndex)];
    CHECK(hull.kind == static_cast<std::uint8_t>(ColliderShape::ConvexHull));
    CHECK(hull.points.size() == 8u);
    CHECK(!hull.isStatic);

    // Nav input: 2 floor triangles (area 3) + 2 ramp triangles (too steep -> 0),
    // in model space (the ramp node is translated by x = 20).
    REQUIRE(model.navSource.triangleAreas.size() == 4u);
    CHECK(std::count(model.navSource.triangleAreas.begin(), model.navSource.triangleAreas.end(),
                     std::uint8_t{3}) == 2);
    CHECK(std::count(model.navSource.triangleAreas.begin(), model.navSource.triangleAreas.end(),
                     std::uint8_t{0}) == 2);
    float maxX = -1e30f;
    for (const glm::vec3& p : model.navSource.vertices) {
        maxX = std::max(maxX, p.x);
    }
    CHECK(std::abs(maxX - 21.0f) < 1e-4f);
    CHECK(model.bakeProvenance.collisionHook == "ge.default-collision");
    CHECK(model.bakeProvenance.navHook == "ge.default-navsource");

    // Headless instantiation (dedicated server path): components, colliders and
    // nav areas exist without any GPU resource.
    ECSManager ecs;
    Scene scene(ecs);
    std::vector<assets::AssetGuid> spawned;
    scene::ModelInstantiateOptions opts;
    opts.spawnPrefab = [&](const assets::AssetGuid& g, Entity) { spawned.push_back(g); };
    const auto r = scene::instantiateModelNodes(model, model.guid, scene,
                                                scene::defaultComponentRegistry(), opts);
    REQUIRE(r.ok);
    CHECK(spawned.size() == 1u && spawned[0] == crate->prefabGuid);
    std::size_t live = 0;
    for (const Entity e : r.nodes) {
        live += e.isValid() ? 1u : 0u;
    }
    CHECK(live == 5u); // ge_hidden proxy skipped
    const Entity spawnEnt = r.nodes[static_cast<std::size_t>(spawn - model.nodes.data())];
    const auto* sp = ecs.tryGetComponent<SpawnPointComponent>(spawnEnt);
    REQUIRE(sp != nullptr);
    CHECK(sp->team == 1 && sp->tag == "blue");
    CHECK(ecs.hasComponent<TransientComponent>(spawnEnt));
    const Entity floorEnt = r.nodes[static_cast<std::size_t>(floor - model.nodes.data())];
    const auto* col = ecs.tryGetComponent<ColliderComponent>(floorEnt);
    REQUIRE(col != nullptr);
    CHECK(col->shape == ColliderShape::TriangleMesh);
    CHECK(col->bakedSource == model.guid && col->bakedShapeIndex == floor->collisionShapeIndex);
    CHECK(ecs.tryGetComponent<NavAreaComponent>(floorEnt)->areaId == 3u);
    const Entity crateEnt = r.nodes[static_cast<std::size_t>(crate - model.nodes.data())];
    CHECK(ecs.tryGetComponent<TriggerVolumeComponent>(crateEnt)->halfExtents == glm::vec3(1, 2, 3));
    opts.includeEditorOnly = true;
    ECSManager ecs2;
    Scene scene2(ecs2);
    const auto r2 = scene::instantiateModelNodes(model, model.guid, scene2,
                                                 scene::defaultComponentRegistry(), opts);
    CHECK(r2.nodes[static_cast<std::size_t>(proxy - model.nodes.data())].isValid());
}

TEST_CASE("m4-06 invalid custom properties fail the cook with the node name")
{
    const std::vector<std::pair<std::string, std::string>> cases = {
        {R"({"ge_components": {"Warp": {}}})", "Warp"},
        {R"({"ge_components": {"SpawnPoint": {"team": "red"}}})", "team"},
        {R"({"ge_collider": "pyramid"})", "pyramid"},
        {R"({"ge_nav": "swim"})", "swim"},
        {R"({"ge_prefab": "../nope.prefab"})", "not a prefab"},
        {R"({"ge_components": "{not json"})", "valid JSON"},
    };
    for (const auto& [props, needle] : cases) {
        TempDir tmp("badprops");
        std::vector<GltfNode> nodes(1);
        nodes[0].name = "BadNode";
        nodes[0].mesh = 0;
        nodes[0].extras = extras(props);
        writeText(tmp.path / "src/m.gltf", buildGltf({cubeMesh()}, nodes, {0}));
        const cook::CookSummary s = cookTree(tmp.path / "src", tmp.path / "cache");
        CHECK(!s.success);
        bool mentioned = false;
        for (const std::string& e : s.errors) {
            mentioned = mentioned || (e.find("BadNode") != std::string::npos &&
                                      e.find(needle) != std::string::npos);
        }
        CHECK(mentioned);
    }
}

TEST_CASE("m4-06 replacing a bake hook recooks affected assets and records provenance")
{
    struct TestHook final : cook::ICollisionBakeHook {
        std::string_view name() const noexcept override
        {
            return "test.jolt-stand-in";
        }
        std::uint32_t version() const noexcept override
        {
            return 7;
        }
        bool bake(const cook::CollisionBakeInput& in, assets::CookedCollisionShape& out,
                  std::string* err) override
        {
            cook::DefaultCollisionBakeHook def;
            if (!def.bake(in, out, err)) {
                return false;
            }
            out.layer = 99; // observable change
            return true;
        }
    };
    TempDir tmp("hooks");
    writeArenaGltf(tmp.path / "src");
    REQUIRE(cookTree(tmp.path / "src", tmp.path / "cache").success);
    const cook::CookSummary noop = cookTree(tmp.path / "src", tmp.path / "cache");
    CHECK(noop.cookedAssets == 0u);

    cook::BakeHookRegistry::instance().setCollisionHook(std::make_shared<TestHook>());
    const cook::CookSummary again = cookTree(tmp.path / "src", tmp.path / "cache");
    cook::BakeHookRegistry::instance().resetToDefaults();
    REQUIRE(again.success);
    bool modelRecooked = false;
    bool prefabRecooked = false;
    for (const auto& rep : again.reports) {
        modelRecooked =
            modelRecooked || (rep.logicalPath == "levels/arena.gltf" && !rep.wasUpToDate);
        prefabRecooked =
            prefabRecooked || (rep.logicalPath == "prefabs/crate.prefab" && !rep.wasUpToDate);
    }
    CHECK(modelRecooked);
    CHECK(prefabRecooked); // the salt covers every type that can hold baked data
    assets::CookedSceneData model;
    REQUIRE(loadCooked(tmp.path / "cache", "levels/arena.gltf", model));
    CHECK(model.bakeProvenance.collisionHook == "test.jolt-stand-in");
    CHECK(model.bakeProvenance.collisionHookVersion == 7u);
    CHECK(std::all_of(model.collisionShapes.begin(), model.collisionShapes.end(),
                      [](const auto& sh) { return sh.layer == 99u; }));
}

// ===========================================================================
// Levels: document -> cooked level with baked collision/nav, runtime load
// ===========================================================================

TEST_CASE("m4-06 level cook bakes Collider/NavArea entities and placed models")
{
    TempDir tmp("level");
    const auto src = tmp.path / "src";
    const auto cache = tmp.path / "cache";
    writeArenaGltf(src);
    // A standalone mesh asset for MeshRenderer-based colliders.
    writeText(src / "meshes/block.obj",
              "v -1 0 -1\nv 1 0 -1\nv 1 0 1\nv -1 0 1\nv -1 2 -1\nv 1 2 -1\nv 1 2 1\nv -1 2 1\n"
              "f 1 3 2\nf 1 4 3\nf 5 6 7\nf 5 7 8\nf 1 2 6\nf 1 6 5\nf 2 3 7\nf 2 7 6\n"
              "f 3 4 8\nf 3 8 7\nf 4 1 5\nf 4 5 8\n");
    REQUIRE(cookTree(src, cache).success); // cook meshes/models first to learn their GUIDs
    assets::AssetDatabase db(src, cache);
    REQUIRE(db.scan(false));
    const assets::AssetGuid blockGuid = db.findByPath("meshes/block.obj")->guid;
    const assets::AssetGuid arenaGuid = db.findByPath("levels/arena.gltf")->guid;
    const assets::AssetGuid crateGuid = db.findByPath("prefabs/crate.prefab")->guid;

    std::ostringstream level;
    level << R"({"format": "ge.level", "format_version": 2, "name": "Baked", "entities": [
      {"id": 1, "parent": [], "components": {
        "Name": {"$version": 1, "value": "Wall"},
        "Transform": {"$version": 1, "position": [100, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]},
        "MeshRenderer": {"$version": 1, "mesh": ")"
          << blockGuid.toString() << R"(", "materials": []},
        "Collider": {"$version": 1, "shape": "ConvexHull"},
        "NavArea": {"$version": 1, "kind": "Walkable", "areaId": 5}}},
      {"id": 2, "parent": [], "components": {
        "Name": {"$version": 1, "value": "Arena"},
        "Transform": {"$version": 1, "position": [0, 10, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]},
        "Model": {"$version": 1, "model": ")"
          << arenaGuid.toString() << R"("}}},
      {"id": 3, "parent": [], "prefab": ")"
          << crateGuid.toString() << R"(",
       "overrides": [{"target": [1], "component": "Transform", "component_version": 1,
                      "property": "position", "value": [1, 2, 3]}]},
      {"id": 4, "parent": [3], "components": {
        "Name": {"$version": 1, "value": "Trigger"},
        "Transform": {"$version": 1, "position": [0, 0, 0], "rotation": [0, 0, 0, 1], "scale": [1, 1, 1]},
        "Collider": {"$version": 1, "shape": "Box", "halfExtents": [3, 1, 3], "isTrigger": true}}}
    ]})";
    writeText(src / "levels/baked.level", level.str());
    const cook::CookSummary s = cookTree(src, cache);
    REQUIRE(s.success);

    assets::CookedLevelData lvl;
    REQUIRE(loadCooked(cache, "levels/baked.level", lvl));
    CHECK(lvl.name == "Baked");
    REQUIRE(lvl.entities.size() == 4u);
    REQUIRE(lvl.collisionShapes.size() == 2u);
    CHECK(lvl.collisionShapes[0].kind == static_cast<std::uint8_t>(ColliderShape::ConvexHull));
    CHECK(lvl.collisionShapes[0].points.size() == 8u);
    CHECK(lvl.collisionShapes[1].kind == static_cast<std::uint8_t>(ColliderShape::Box));
    CHECK(lvl.collisionShapes[1].halfExtents == glm::vec3(3, 1, 3)); // authored, not refit
    CHECK(lvl.collisionShapes[1].isTrigger);
    CHECK(std::find(lvl.dependencies.begin(), lvl.dependencies.end(), blockGuid) !=
          lvl.dependencies.end());

    // Nav: 12 wall triangles in world space (x around 100) plus the arena
    // model's 4 triangles lifted by its entity (y + 10).
    REQUIRE(lvl.navSource.triangleAreas.size() == 16u);
    bool wallAtX100 = false;
    bool arenaLifted = false;
    for (const glm::vec3& p : lvl.navSource.vertices) {
        wallAtX100 = wallAtX100 || std::abs(p.x - 101.0f) < 1e-3f;
        arenaLifted = arenaLifted || std::abs(p.y - 10.0f) < 1e-3f;
    }
    CHECK(wallAtX100);
    CHECK(arenaLifted);

    // Runtime (headless-capable): the AssetSystem loads the cooked level and
    // the table instantiates with baked references in place.
    auto device = rhi::createMockDevice();
    assets::AssetSystem sys(*device);
    REQUIRE(sys.setCookCacheRoot(cache));
    assets::LevelHandle lh = sys.loadLevel("levels/baked.level");
    REQUIRE(lh.isReady());
    ECSManager ecs;
    Scene scene(ecs);
    const auto inst = scene::instantiateCookedEntities(lh.get()->entities, scene,
                                                       scene::defaultComponentRegistry());
    REQUIRE(inst.ok);
    std::map<IdPath, Entity> byPath = scene::indexEntitiesByPath(scene);
    const Entity wall = byPath.at({1});
    const auto* wallCol = ecs.tryGetComponent<ColliderComponent>(wall);
    REQUIRE(wallCol != nullptr);
    CHECK(wallCol->bakedSource == lvl.guid && wallCol->bakedShapeIndex == 0);
    CHECK(lvl.collisionShapes[0].sourceIndex >= 0);
    CHECK(lvl.entities[static_cast<std::size_t>(lvl.collisionShapes[0].sourceIndex)].path ==
          (IdPath{1}));
    const Entity crate = byPath.at({3});
    CHECK(ecs.tryGetComponent<PrefabInstanceComponent>(crate)->prefab == crateGuid);
    CHECK(scene.transform(crate)->position() == glm::dvec3(1, 2, 3));
    CHECK(ecs.hasComponent<RotatorComponent>(crate));
    CHECK(ecs.tryGetComponent<Hierarchy>(byPath.at({4}))->parent == crate.index());

    // Prefab spawning at runtime from the cooked prefab.
    assets::PrefabHandle ph = sys.loadPrefab(crateGuid);
    REQUIRE(ph.isReady());
    const auto spawned =
        scene::instantiateCookedPrefab(*ph.get(), scene, scene::defaultComponentRegistry(), 900u);
    REQUIRE(spawned.ok);
    CHECK(ecs.tryGetComponent<SceneEntityId>(spawned.entities[0])->path == (IdPath{900}));
    CHECK(ecs.tryGetComponent<PrefabInstanceComponent>(spawned.entities[0])->prefab == crateGuid);
    CHECK(sys.residentLevelCount() == 1u && sys.residentPrefabCount() == 1u);

    // CPU model data for servers.
    assets::ModelDataHandle md = sys.loadModelData(arenaGuid);
    REQUIRE(md.isReady());
    const auto modelData = md.get();
    REQUIRE(modelData != nullptr);
    CHECK(modelData->collisionShapes.size() == 3u);
}

TEST_CASE("m4-04 cooked formats reject schema and component version mismatches")
{
    assets::CookedLevelData lvl;
    lvl.guid = assets::AssetGuid{1, 2};
    ECSManager ecs;
    Scene scene(ecs);
    const Entity e = scene.createEntity("x");
    ecs.addComponent<SceneEntityId>(e, SceneEntityId{{1}});
    REQUIRE(
        scene::flattenSceneToCookedTable(scene, scene::defaultComponentRegistry(), lvl.entities));
    auto bytes = lvl.serialize();
    // Envelope schema field (offset 8): a level cooked by a future build.
    std::vector<std::uint8_t> future = bytes;
    // GCC 16's -Wnull-dereference reports a false positive on this subscript in
    // Release builds (it cannot see that `bytes` is non-empty after a successful
    // serialize). The explicit size check both silences it and documents the
    // precondition the test relies on.
    REQUIRE(future.size() > 8);
    future[8] = static_cast<std::uint8_t>(assets::kCookedLevelSchemaVersion + 1u);
    assets::CookedLevelData out;
    std::string err;
    CHECK(!assets::CookedLevelData::deserialize(future, out, &err, false));
    CHECK(err.find("schema") != std::string::npos);

    // A component cooked at another version must be recooked, not misread.
    lvl.entities[0].components[0].version += 1u;
    ECSManager ecs2;
    Scene scene2(ecs2);
    const auto r =
        scene::instantiateCookedEntities(lvl.entities, scene2, scene::defaultComponentRegistry());
    CHECK(!r.ok);
    CHECK(r.error.find("recook") != std::string::npos);
    CHECK(ecs2.entityCount() == 0u); // rolled back
}

TEST_CASE("m4-04 schema-1 model scenes from the M4-03 cooker still load and upgrade")
{
    const std::filesystem::path fx =
        std::filesystem::path(GE_SOURCE_ROOT_DIR) / "tests/fixtures/legacy_v1";
    for (const char* name : {"outpost.schema1.gescene", "tri_lamp.schema1.gescene"}) {
        const auto bytes = readBytes(fx / name);
        REQUIRE(!bytes.empty());
        assets::CookedSceneData v1;
        std::string err;
        REQUIRE(assets::CookedSceneData::deserialize(bytes, v1, &err));
        CHECK(v1.sourceSchemaVersion == 1u);
        CHECK(v1.collisionShapes.empty() && v1.navSource.empty());
        // Re-serializing upgrades to schema 2 with identical hierarchy data.
        assets::CookedSceneData v2;
        REQUIRE(assets::CookedSceneData::deserialize(v1.serialize(), v2, &err));
        CHECK(v2.sourceSchemaVersion == assets::kCookedSceneSchemaVersion);
        REQUIRE(v2.nodes.size() == v1.nodes.size());
        for (std::size_t i = 0; i < v1.nodes.size(); ++i) {
            CHECK(v2.nodes[i].name == v1.nodes[i].name);
            CHECK(v2.nodes[i].translation == v1.nodes[i].translation);
            CHECK(v2.nodes[i].parentIndex == v1.nodes[i].parentIndex);
        }
        // And both instantiate headless.
        ECSManager ecs;
        Scene scene(ecs);
        CHECK(
            scene::instantiateModelNodes(v1, v1.guid, scene, scene::defaultComponentRegistry()).ok);
    }
    assets::CookedSceneData tri;
    REQUIRE(assets::CookedSceneData::deserialize(readBytes(fx / "tri_lamp.schema1.gescene"), tri));
    REQUIRE(tri.nodes.size() == 3u);
    CHECK(tri.nodes[1].name == "Tri" && tri.nodes[1].translation == glm::dvec3(1, 2, 3));
    CHECK(tri.lights.size() == 1u && tri.nodes[2].lightIndex == 0);
}

TEST_CASE("m4-07 cooked mesh loader rejects out-of-range material and base-vertex values")
{
    assets::CookedMeshData mesh;
    mesh.guid = assets::AssetGuid{3, 4};
    assets::CookedMeshLod lod;
    for (int i = 0; i < 3; ++i) {
        assets::CookedVertex v;
        v.position = glm::vec3(static_cast<float>(i), 0, 0);
        lod.vertices.push_back(v);
    }
    lod.indices = {0, 1, 2};
    assets::CookedSubMesh sm;
    sm.indexCount = 3;
    lod.subMeshes.push_back(sm);
    mesh.lods.push_back(lod);
    assets::CookedMeshData out;
    REQUIRE(assets::CookedMeshData::deserialize(mesh.serialize(), out));

    // Regression for the fuzz_cooked_scene OOM: a ~2^32 material index.
    mesh.lods[0].subMeshes[0].materialIndex = 0xFFFFFFF0u;
    std::string err;
    CHECK(!assets::CookedMeshData::deserialize(mesh.serialize(), out, &err));
    CHECK(err.find("material index") != std::string::npos);
    mesh.lods[0].subMeshes[0].materialIndex = 0;
    mesh.lods[0].subMeshes[0].baseVertex = 2; // index 2 + 2 >= 3 vertices
    CHECK(!assets::CookedMeshData::deserialize(mesh.serialize(), out, &err));
    CHECK(err.find("baseVertex") != std::string::npos);
    mesh.lods[0].subMeshes[0].baseVertex = -1; // index 0 - 1 < 0
    CHECK(!assets::CookedMeshData::deserialize(mesh.serialize(), out, &err));
}
