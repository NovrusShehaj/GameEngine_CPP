// tests/m4_scene_serialization_tests.cpp
// M4-04: JSON, component reflection, scene/prefab documents with nested prefabs and
// overrides, document + component format upgrades, and bit-identical round trips.
#include "testing_framework.h"

#include "core/Scene.h"
#include "core/Transform.h"
#include "core/json.h"
#include "ecs/ECSManager.h"
#include "scene/components.h"
#include "scene/reflection.h"
#include "scene/scene_document.h"
#include "scene/scene_serializer.h"

#include <glm/gtc/quaternion.hpp>

#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>

#ifndef GE_SOURCE_ROOT_DIR
#define GE_SOURCE_ROOT_DIR "."
#endif

using namespace ge;
using namespace ge::scene;

namespace
{

const assets::AssetGuid kCrateGuid =
    assets::AssetGuid::parse("11111111-2222-4333-8444-555555555555");
const assets::AssetGuid kStackGuid =
    assets::AssetGuid::parse("aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee");
const assets::AssetGuid kMeshGuid =
    assets::AssetGuid::parse("0aed22d4-5d40-50e6-a221-ca9b89320ea0");

std::string readText(const std::filesystem::path& p)
{
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

Entity makeEntity(Scene& scene, std::uint64_t id, const std::string& name,
                  const glm::dvec3& pos = glm::dvec3(0.0))
{
    const Entity e = scene.createEntity(name);
    scene.ecs().addComponent<SceneEntityId>(e, SceneEntityId{{id}});
    scene.transform(e)->setPosition(pos);
    return e;
}

std::string captureText(const SceneSerializer& ser, const Scene& scene, DocumentKind kind,
                        const std::string& name)
{
    SceneDocument doc;
    std::string err;
    if (!ser.capture(scene, kind, name, doc, &err)) {
        std::printf("  capture failed: %s\n", err.c_str());
        return {};
    }
    return writeSceneDocument(doc, &ser.registry());
}

bool readDoc(const std::string& text, SceneDocument& doc, std::string* err = nullptr)
{
    DocumentReadOptions opts;
    opts.registry = &defaultComponentRegistry();
    std::string e;
    const bool ok = readSceneDocument(text, doc, opts, &e);
    if (!ok) {
        std::printf("  read failed: %s\n", e.c_str());
    }
    if (err != nullptr) {
        *err = e;
    }
    return ok;
}

// Crate prefab: root "Crate" (id 1) with a child "Lid" (id 2, MeshRenderer).
SceneDocument makeCratePrefab()
{
    const ComponentRegistry& reg = defaultComponentRegistry();
    ECSManager ecs;
    Scene scene(ecs);
    const Entity root = makeEntity(scene, 1, "Crate");
    const Entity lid = makeEntity(scene, 2, "Lid", glm::dvec3(0.0, 0.5, 0.0));
    scene.setParent(lid, root);
    MeshRendererComponent mr;
    mr.mesh = kMeshGuid;
    ecs.addComponent<MeshRendererComponent>(lid, mr);
    SceneSerializer ser(reg, nullptr);
    SceneDocument doc;
    std::string err;
    REQUIRE(ser.capture(scene, DocumentKind::Prefab, "Crate", doc, &err));
    return doc;
}

} // namespace

// ===========================================================================
// JSON
// ===========================================================================

namespace
{
// Bit-for-bit, so -0.0 and 0.0 differ: the tests check exact storage.
bool sameBits(const glm::quat& a, const glm::quat& b)
{
    using Bytes = std::array<unsigned char, sizeof(glm::quat)>;
    return std::bit_cast<Bytes>(a) == std::bit_cast<Bytes>(b);
}
} // namespace

TEST_CASE("m4-04 json: canonical write round-trips and preserves member order")
{
    const std::string text =
        "{\"b\": 1, \"a\": [1, 2.5, -0, 1e+20], \"s\": \"x\\n\\u00e9\\ud83d\\ude00\","
        " \"o\": {\"z\": true, \"y\": null}, \"e\": [], \"f\": {}}";
    json::Value v;
    std::string err;
    REQUIRE(json::parse(text, v, &err));
    CHECK(v.members().front().first == "b");
    const std::string once = json::write(v);
    json::Value again;
    REQUIRE(json::parse(once, again, &err));
    CHECK(again == v);
    CHECK(json::write(again) == once);
    CHECK(v.find("s")->asString() == "x\n\xC3\xA9\xF0\x9F\x98\x80");
    CHECK(once.back() == '\n');
    CHECK(once.find("\"a\": [1, 2.5, -0, 1e+20]") != std::string::npos);
}

TEST_CASE("m4-04 json: strict parser rejects malformed and hostile input")
{
    json::Value v;
    std::string err;
    CHECK(!json::parse("{\"a\": 1, \"a\": 2}", v, &err)); // duplicate key
    CHECK(err.find("duplicate") != std::string::npos);
    CHECK(!json::parse("[1, 2,]", v));
    CHECK(!json::parse("{\"a\": 01}", v));
    CHECK(!json::parse("\"\xC0\xAF\"", v)); // overlong UTF-8
    CHECK(!json::parse("\"\\ud800\"", v));  // lone surrogate
    CHECK(!json::parse("\"a\x01\"", v));    // raw control char
    CHECK(!json::parse("[1] x", v));        // trailing garbage
    CHECK(!json::parse("NaN", v));
    std::string deep(200, '[');
    deep += std::string(200, ']');
    CHECK(!json::parse(deep, v, &err));
    CHECK(err.find("depth") != std::string::npos);
    json::ParseOptions small;
    small.maxElements = 3;
    CHECK(!json::parse("[1, 2, 3, 4]", v, nullptr, small));
}

TEST_CASE("m4-04 json: shortest float/double lexemes read back bit-identically")
{
    std::mt19937 rng(1234u);
    std::uniform_int_distribution<std::uint32_t> bits32;
    std::uniform_int_distribution<std::uint64_t> bits64;
    int failures = 0;
    for (int i = 0; i < 20000; ++i) {
        const float f = std::bit_cast<float>(bits32(rng));
        if (std::isfinite(f)) {
            float back = 0.0f;
            const json::Value j = json::Value::fromFloat(f);
            if (!j.getFloat(back) ||
                std::bit_cast<std::uint32_t>(back) != std::bit_cast<std::uint32_t>(f)) {
                ++failures;
            }
        }
        const double d = std::bit_cast<double>(bits64(rng));
        if (std::isfinite(d)) {
            double back = 0.0;
            const json::Value j = json::Value::fromDouble(d);
            if (!j.getDouble(back) ||
                std::bit_cast<std::uint64_t>(back) != std::bit_cast<std::uint64_t>(d)) {
                ++failures;
            }
        }
    }
    CHECK(failures == 0);
    std::int64_t i64 = 0;
    CHECK(!json::Value::numberLexeme("1.5").getInt64(i64));
    std::uint32_t u32 = 0;
    CHECK(!json::Value::fromInt(-1).getUInt32(u32));
    CHECK(json::Value::fromUInt(4294967295u).getUInt32(u32) && u32 == 4294967295u);
}

// ===========================================================================
// Reflection
// ===========================================================================

TEST_CASE("m4-04 reflection: built-in registry exposes every serializable component")
{
    const ComponentRegistry& reg = defaultComponentRegistry();
    for (const char* name :
         {"Name", "Transform", "MeshRenderer", "Model", "Light", "Camera", "Rotator", "SpawnPoint",
          "TriggerVolume", "AudioEmitter", "Collider", "NavArea"}) {
        CHECK(reg.find(name) != nullptr);
    }
    CHECK(reg.find<Transform>() == reg.find("Transform"));
    CHECK(reg.find("Hierarchy") == nullptr); // structural, not a property bag
    const auto sorted = reg.sortedSerializableTypes();
    for (std::size_t i = 1; i < sorted.size(); ++i) {
        CHECK(sorted[i - 1]->name < sorted[i]->name);
    }
    ComponentRegistry local;
    struct Dummy {
        float x = 0.0f;
    };
    local.add<Dummy>("Dummy").field("x", &Dummy::x);
    bool threw = false;
    try {
        local.add<Dummy>("Other");
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
    threw = false;
    try {
        struct Bad {
            int y = 0;
        };
        local.add<Bad>("Bad").field("9lives", &Bad::y);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

TEST_CASE("m4-04 reflection: properties round-trip through JSON and the binary stream")
{
    const ComponentRegistry& reg = defaultComponentRegistry();
    const ComponentTypeInfo* light = reg.find("Light");
    REQUIRE(light != nullptr);
    LightComponent l;
    l.type = LightType::Spot;
    l.color = glm::vec3(0.1f, 0.2f, 0.3f);
    l.intensity = 7.25f;
    l.innerConeRadians = 0.3f;
    l.castsShadows = true;
    const json::Value j = componentToJson(*light, &l);
    CHECK(j.find("type")->asString() == "Spot");
    LightComponent fromJson;
    std::string err;
    REQUIRE(componentFromJson(*light, j, &fromJson, true, &err));
    CHECK(fromJson.type == LightType::Spot);
    CHECK(fromJson.color == l.color);
    CHECK(fromJson.intensity == 7.25f);
    CHECK(fromJson.castsShadows);

    const auto bytes = encodeComponentBinary(*light, &l);
    LightComponent fromBin;
    BinaryDecodeStats stats;
    REQUIRE(decodeComponentBinary(*light, bytes, &fromBin, &err, &stats));
    CHECK(stats.applied == light->properties.size());
    CHECK(fromBin.innerConeRadians == 0.3f);
    CHECK(fromBin.type == LightType::Spot);

    // Truncations are rejected without crashing; trailing bytes too.
    for (std::size_t cut = 0; cut < bytes.size(); ++cut) {
        LightComponent t;
        CHECK(!decodeComponentBinary(*light, std::span(bytes.data(), cut), &t));
    }
    auto padded = bytes;
    padded.push_back(0);
    LightComponent t2;
    CHECK(!decodeComponentBinary(*light, padded, &t2));

    // Transform keeps doubles exact and quaternions bit-identical.
    const ComponentTypeInfo* tr = reg.find("Transform");
    Transform t;
    t.setPosition(glm::dvec3(125432.875, -18.25, -98765.123456789));
    t.setRotation(glm::normalize(glm::quat(0.3f, 0.1f, 0.9f, -0.2f)));
    const glm::quat q0 = t.rotation();
    Transform back;
    REQUIRE(componentFromJson(*tr, componentToJson(*tr, &t), &back, true, &err));
    CHECK(back.position() == t.position());
    CHECK(sameBits(back.rotation(), q0));

    // Enum out of range and wrong types are errors.
    PropertyValue v;
    CHECK(!propertyFromJson(*light->findProperty("type"), json::Value::string("Laser"), v));
    CHECK(!propertyFromJson(*light->findProperty("color"), json::Value::fromInt(1), v));
}

TEST_CASE("m4-04 reflection: Transform stores unit quaternions bit-for-bit")
{
    std::mt19937 rng(7u);
    std::uniform_real_distribution<float> d(-1.0f, 1.0f);
    int changed = 0;
    for (int i = 0; i < 5000; ++i) {
        const glm::quat q = glm::normalize(glm::quat(d(rng), d(rng), d(rng), d(rng)));
        Transform t;
        t.setRotation(q);
        if (!sameBits(t.rotation(), q)) {
            ++changed;
        }
    }
    CHECK(changed == 0);
    Transform t;
    t.setRotation(glm::quat(2.0f, 0.0f, 0.0f, 0.0f)); // non-unit is still normalized
    CHECK(std::abs(glm::length(t.rotation()) - 1.0f) < 1e-6f);
}

namespace
{
// Test-only component with a real three-version history, exercising the
// per-component upgrade framework end to end.
struct TurretComponent {
    float rangeMeters = 10.0f;
    float turnRateRadians = 1.0f;
};

void registerTurret(ComponentRegistry& reg)
{
    reg.add<TurretComponent>("Turret", 3)
        .field("rangeMeters", &TurretComponent::rangeMeters)
        .field("turnRateRadians", &TurretComponent::turnRateRadians)
        // v1 -> v2: "range" was renamed to "rangeMeters".
        .upgrade(1,
                 [](json::Value& p, std::string*) {
                     if (json::Value* r = p.find("range")) {
                         json::Value moved = *r;
                         p.erase("range");
                         p.set("rangeMeters", std::move(moved));
                     }
                     return true;
                 })
        // v2 -> v3: "turnRateDegrees" became "turnRateRadians".
        .upgrade(2, [](json::Value& p, std::string* err) {
            if (json::Value* deg = p.find("turnRateDegrees")) {
                float d = 0.0f;
                if (!deg->getFloat(d)) {
                    *err = "turnRateDegrees must be a number";
                    return false;
                }
                p.erase("turnRateDegrees");
                p.set("turnRateRadians", json::Value::fromFloat(glm::radians(d)));
            }
            return true;
        });
}
} // namespace

TEST_CASE("m4-04 versioning: component data and overrides upgrade across versions")
{
    ComponentRegistry reg;
    registerBuiltinComponents(reg);
    registerTurret(reg);

    // A v1 component in a plain entity and a v2 override inside an instance.
    const std::string text = R"({
  "format": "ge.level", "format_version": 2, "name": "old",
  "entities": [
    {"id": 1, "parent": [], "components": {
        "Turret": {"$version": 1, "range": 25, "turnRateDegrees": 90}}},
    {"id": 2, "parent": [], "prefab": "11111111-2222-4333-8444-555555555555",
     "overrides": [{"target": [1], "component": "Turret", "component_version": 2,
                    "property": "turnRateDegrees", "value": 180}]}
  ]
})";
    DocumentReadOptions opts;
    opts.registry = &reg;
    SceneDocument doc;
    DocumentLoadReport report;
    std::string err;
    REQUIRE(readSceneDocument(text, doc, opts, &err, &report));
    CHECK(report.componentUpgrades == 2);
    const ComponentData* turret = doc.entities[0].findComponent("Turret");
    REQUIRE(turret != nullptr);
    CHECK(turret->version == 3);
    float range = 0.0f;
    float rate = 0.0f;
    CHECK(turret->properties.find("rangeMeters")->getFloat(range) && range == 25.0f);
    CHECK(turret->properties.find("turnRateRadians")->getFloat(rate) &&
          std::abs(rate - glm::radians(90.0f)) < 1e-6f);
    REQUIRE(doc.entities[1].overrides.size() == 1u);
    CHECK(doc.entities[1].overrides[0].property == "turnRateRadians");
    CHECK(doc.entities[1].overrides[0].componentVersion == 3);

    // The upgraded document writes the current versions, and re-reading it
    // performs no further upgrades.
    const std::string written = writeSceneDocument(doc, &reg);
    SceneDocument again;
    DocumentLoadReport report2;
    REQUIRE(readSceneDocument(written, again, opts, &err, &report2));
    CHECK(report2.componentUpgrades == 0);
    CHECK(writeSceneDocument(again, &reg) == written);

    // Data from a newer build is refused rather than misread.
    const std::string future = R"({"format": "ge.level", "format_version": 2, "name": "",
      "entities": [{"id": 1, "parent": [], "components": {"Turret": {"$version": 4}}}]})";
    CHECK(!readSceneDocument(future, again, opts, &err));
    CHECK(err.find("not supported") != std::string::npos);
    const std::string futureFormat =
        R"({"format": "ge.level", "format_version": 3, "entities": []})";
    CHECK(!readSceneDocument(futureFormat, again, opts, &err));
    CHECK(err.find("newer") != std::string::npos);
}

TEST_CASE("m4-04 versioning: legacy v1 .scene fixture upgrades to the v2 document model")
{
    const std::filesystem::path root =
        std::filesystem::path(GE_SOURCE_ROOT_DIR) / "tests/fixtures/legacy_v1/src";
    const std::string text = readText(root / "scenes/outpost.scene");
    REQUIRE(!text.empty());
    CHECK(isLegacySceneDocument(text));

    // GUIDs as recorded by the M4-03 cooker in the fixture's .meta sidecars.
    const auto guidFromMeta = [&](const char* rel) {
        const std::string meta = readText(root / (std::string(rel) + ".meta"));
        const std::size_t p = meta.find("guid = ");
        return assets::AssetGuid::parse(meta.substr(p + 7, 36));
    };
    const assets::AssetGuid crate = guidFromMeta("meshes/crate.obj");
    const assets::AssetGuid mat = guidFromMeta("materials/crate.mat");
    const assets::AssetGuid hum = guidFromMeta("audio/hum.wav");
    REQUIRE(crate.valid() && mat.valid() && hum.valid());

    DocumentReadOptions opts;
    opts.registry = &defaultComponentRegistry();
    opts.resolveReference = [&](std::string_view ref) {
        if (ref == "../meshes/crate.obj") {
            return crate;
        }
        if (ref == "../materials/crate.mat") {
            return mat;
        }
        if (ref == "../audio/hum.wav") {
            return hum;
        }
        return assets::AssetGuid::nil();
    };
    SceneDocument doc;
    DocumentLoadReport report;
    std::string err;
    REQUIRE(readSceneDocument(text, doc, opts, &err, &report));
    CHECK(report.sourceFormatVersion == 1);
    CHECK(report.formatUpgraded);
    CHECK(doc.name == "OutpostLevel");
    REQUIRE(doc.entities.size() == 3u);

    // Instantiate and verify the values the legacy cooker would have produced.
    ECSManager ecs;
    Scene scene(ecs);
    SceneSerializer ser(defaultComponentRegistry(), nullptr);
    const InstantiateResult r = ser.instantiate(doc, scene);
    REQUIRE(r.ok);
    const Entity sun = r.entities.at({1});
    const Entity beacon = r.entities.at({2});
    const Entity search = r.entities.at({3});
    CHECK(ecs.tryGetComponent<Name>(beacon)->value == "DistantBeacon");
    CHECK(ecs.tryGetComponent<Hierarchy>(beacon)->parent == sun.index());
    CHECK(ecs.tryGetComponent<Hierarchy>(search)->parent == beacon.index());
    CHECK(scene.transform(beacon)->position() == glm::dvec3(125432.875, -18.25, -98765.125));
    CHECK(scene.transform(beacon)->scale() == glm::vec3(2.0f));
    const auto* mr = ecs.tryGetComponent<MeshRendererComponent>(beacon);
    REQUIRE(mr != nullptr);
    CHECK(mr->mesh == crate);
    CHECK(mr->materials.size() == 2u && mr->materials[1] == mat);
    CHECK(!mr->castsShadows);
    CHECK(ecs.tryGetComponent<AudioEmitterComponent>(beacon)->clip == hum);
    const auto* sunLight = ecs.tryGetComponent<LightComponent>(sun);
    REQUIRE(sunLight != nullptr);
    CHECK(sunLight->type == LightType::Directional);
    CHECK(sunLight->intensity == 4.5f);
    CHECK(sunLight->castsShadows);
    const auto* spot = ecs.tryGetComponent<LightComponent>(search);
    REQUIRE(spot != nullptr);
    CHECK(spot->type == LightType::Spot);
    CHECK(std::abs(spot->innerConeRadians - glm::radians(15.0f)) < 1e-6f);
    CHECK(std::abs(spot->outerConeRadians - glm::radians(30.0f)) < 1e-6f);
    const glm::quat q = scene.transform(search)->rotation();
    CHECK(std::abs(glm::length(q) - 1.0f) < 1e-6f);
    CHECK(std::abs(q.w - 0.9238795f) < 1e-5f && std::abs(q.x - 0.3826834f) < 1e-5f);

    // The upgraded level saves as v2 and is stable from then on.
    const std::string v2 = captureText(ser, scene, DocumentKind::Level, doc.name);
    CHECK(v2.find("\"format_version\": 2") != std::string::npos);
    SceneDocument reread;
    REQUIRE(readDoc(v2, reread));
    ECSManager ecs2;
    Scene scene2(ecs2);
    REQUIRE(ser.instantiate(reread, scene2).ok);
    CHECK(captureText(ser, scene2, DocumentKind::Level, reread.name) == v2);
}

TEST_CASE("m4-04 documents: validation rejects malformed documents")
{
    SceneDocument doc;
    std::string err;
    const auto bad = [&](const char* text) {
        const bool ok = readDoc(text, doc, &err);
        return !ok;
    };
    CHECK(
        bad(R"({"format": "ge.level", "format_version": 2, "entities": [{"id": 1}, {"id": 1}]})"));
    CHECK(bad(R"({"format": "ge.level", "format_version": 2, "entities": [{"id": 0}]})"));
    CHECK(
        bad(R"({"format": "ge.prefab", "format_version": 2, "entities": [{"id": 1}, {"id": 2}]})"));
    CHECK(bad(
        R"({"format": "ge.level", "format_version": 2, "entities": [{"id": 1, "parent": [9]}]})"));
    CHECK(bad(R"({"format": "ge.level", "format_version": 2, "entities": [
                 {"id": 1, "parent": [2]}, {"id": 2, "parent": [1]}]})"));
    CHECK(bad(R"({"format": "ge.level", "format_version": 2, "entities": [
                 {"id": 1, "components": {"Warp": {}}}]})"));
    CHECK(bad(R"({"format": "ge.level", "format_version": 2, "entities": [
                 {"id": 1, "components": {"Light": {"wattage": 60}}}]})"));
    CHECK(bad(R"({"format": "ge.level", "format_version": 2, "entities": [
                 {"id": 1, "overrides": []}]})"));
    CHECK(bad(R"({"format": "ge.mystery", "format_version": 2, "entities": []})"));
    CHECK(bad("{\"format\": \"ge.level\", \"format_version\": 2, \"entities\": [{\"id\": 1, "
              "\"colour\": 1}]}"));
    CHECK(!bad(R"({"format": "ge.level", "format_version": 2, "entities": []})"));
}

// ===========================================================================
// Prefabs, nesting, overrides, round trips
// ===========================================================================

TEST_CASE("m4-04 prefabs: plain level round-trips save/load bit-identically")
{
    const ComponentRegistry& reg = defaultComponentRegistry();
    ECSManager ecs;
    Scene scene(ecs);
    const Entity floor = makeEntity(scene, 1, "Floor", glm::dvec3(0.0, -1.0, 0.0));
    const Entity lamp = makeEntity(scene, 2, "Lamp", glm::dvec3(3.3, 2.2, 1.1));
    scene.setParent(lamp, floor);
    LightComponent light;
    light.type = LightType::Point;
    light.intensity = 0.1f; // not exactly representable
    ecs.addComponent<LightComponent>(lamp, light);
    ecs.addComponent<RotatorComponent>(floor, RotatorComponent{glm::vec3(0, 1, 0), 33.3f});
    scene.transform(lamp)->setEulerAngles(glm::vec3(0.1f, 0.7f, -0.3f));

    SceneSerializer ser(reg, nullptr);
    const std::string first = captureText(ser, scene, DocumentKind::Level, "Plain");
    REQUIRE(!first.empty());
    for (int cycle = 0; cycle < 3; ++cycle) {
        SceneDocument doc;
        REQUIRE(readDoc(first, doc));
        ECSManager e2;
        Scene s2(e2);
        const InstantiateResult r = ser.instantiate(doc, s2);
        REQUIRE(r.ok);
        CHECK(captureText(ser, s2, DocumentKind::Level, "Plain") == first);
    }
}

TEST_CASE("m4-04 prefabs: instance overrides, removals and additions are captured by diff")
{
    const ComponentRegistry& reg = defaultComponentRegistry();
    InMemoryPrefabSource prefabs;
    prefabs.add(kCrateGuid, makeCratePrefab());
    SceneSerializer ser(reg, &prefabs);

    // Level: two crate instances (ids 10 and 20).
    SceneDocument level;
    level.kind = DocumentKind::Level;
    level.name = "Warehouse";
    for (const std::uint64_t id : {10u, 20u}) {
        EntityRecord inst;
        inst.id = id;
        inst.prefab = kCrateGuid;
        level.entities.push_back(inst);
    }
    ECSManager ecs;
    Scene scene(ecs);
    InstantiateResult r = ser.instantiate(level, scene);
    REQUIRE(r.ok);
    REQUIRE(r.entities.count({10}) == 1u && r.entities.count({10, 2}) == 1u);
    const Entity crateA = r.entities.at({10});
    const Entity lidA = r.entities.at({10, 2});
    const Entity crateB = r.entities.at({20});
    CHECK(ecs.tryGetComponent<PrefabInstanceComponent>(crateA)->prefab == kCrateGuid);
    CHECK(ecs.tryGetComponent<Hierarchy>(lidA)->parent == crateA.index());

    // Unedited instances capture with no overrides at all.
    SceneDocument clean;
    REQUIRE(ser.capture(scene, DocumentKind::Level, "Warehouse", clean));
    CHECK(clean.entities[0].overrides.empty() && clean.entities[1].overrides.empty());

    // Edit: move crate A, rename+raise its lid; remove crate B's lid; give crate
    // B a Rotator; parent a plain entity under crate A's lid.
    scene.transform(crateA)->setPosition(glm::dvec3(5.0, 0.0, 0.0));
    scene.transform(lidA)->setPosition(glm::dvec3(0.0, 0.75, 0.0));
    ecs.tryGetComponent<Name>(lidA)->value = "Open Lid";
    destroyEntityTree(scene, r.entities.at({20, 2}));
    ecs.addComponent<RotatorComponent>(crateB);
    const Entity label = makeEntity(scene, 30, "Label");
    scene.setParent(label, lidA);

    SceneDocument edited;
    std::string err;
    CaptureStats stats;
    REQUIRE(ser.capture(scene, DocumentKind::Level, "Warehouse", edited, &err, &stats));
    CHECK(stats.prefabInstances == 2 && stats.plainEntities == 1);
    const EntityRecord* a = edited.findEntity(10);
    const EntityRecord* b = edited.findEntity(20);
    const EntityRecord* lbl = edited.findEntity(30);
    REQUIRE(a != nullptr && b != nullptr && lbl != nullptr);
    CHECK(a->overrides.size() == 3u); // root position, lid name, lid position
    CHECK(a->overrides[0].target == IdPath{1} && a->overrides[0].property == "position");
    CHECK(a->overrides[1].target == IdPath{2} && a->overrides[1].component == "Name");
    CHECK(a->overrides[2].target == IdPath{2} && a->overrides[2].component == "Transform");
    CHECK(b->removedEntities == std::vector<IdPath>{IdPath{2}});
    REQUIRE(b->addedComponents.size() == 1u);
    CHECK(b->addedComponents[0].component.type == "Rotator");
    CHECK(lbl->parent == (IdPath{10, 2}));

    // Round trip: load the captured level and capture it again.
    const std::string text = writeSceneDocument(edited, &reg);
    SceneDocument reread;
    REQUIRE(readDoc(text, reread));
    ECSManager ecs2;
    Scene scene2(ecs2);
    InstantiateResult r2 = ser.instantiate(reread, scene2);
    REQUIRE(r2.ok);
    CHECK(r2.entities.count({20, 2}) == 0u);
    CHECK(ecs2.tryGetComponent<Name>(r2.entities.at({10, 2}))->value == "Open Lid");
    CHECK(ecs2.tryGetComponent<Hierarchy>(r2.entities.at({30}))->parent ==
          r2.entities.at({10, 2}).index());
    CHECK(captureText(ser, scene2, DocumentKind::Level, "Warehouse") == text);

    // Editor queries: ownership and prefab defaults.
    Entity owner{};
    IdPath local;
    CHECK(ser.prefabOwnership(scene2, r2.entities.at({10, 2}), owner, local));
    CHECK(owner == r2.entities.at({10}) && local == IdPath{2});
    CHECK(!ser.prefabOwnership(scene2, r2.entities.at({30}), owner, local));
    PropertyValue def;
    const ComponentTypeInfo* tr = reg.find("Transform");
    CHECK(
        ser.prefabValue(scene2, r2.entities.at({10, 2}), *tr, tr->propertyIndex("position"), def));
    CHECK(std::get<glm::dvec3>(def) == glm::dvec3(0.0, 0.5, 0.0));
    CHECK(!ser.prefabValue(scene2, r2.entities.at({20}), *reg.find("Rotator"), 0, def));
}

TEST_CASE("m4-04 prefabs: nested prefabs apply overrides inner-to-outer, outermost wins")
{
    const ComponentRegistry& reg = defaultComponentRegistry();
    InMemoryPrefabSource prefabs;
    prefabs.add(kCrateGuid, makeCratePrefab());

    // Stack prefab: root "Stack" (1) with crate instances 5 and 6. The stack
    // lifts instance 6 and tints its lid via an override.
    SceneDocument stack;
    stack.kind = DocumentKind::Prefab;
    stack.name = "Stack";
    {
        EntityRecord root;
        root.id = 1;
        ComponentData name;
        name.type = "Name";
        name.properties.set("value", json::Value::string("Stack"));
        root.components.push_back(name);
        ComponentData tr;
        tr.type = "Transform";
        root.components.push_back(tr);
        stack.entities.push_back(root);
        for (const std::uint64_t id : {5u, 6u}) {
            EntityRecord inst;
            inst.id = id;
            inst.parent = {1};
            inst.prefab = kCrateGuid;
            stack.entities.push_back(inst);
        }
        PropertyOverride lift;
        lift.target = {1};
        lift.component = "Transform";
        lift.property = "position";
        lift.value = json::Value::array();
        lift.value.push(json::Value::fromDouble(0.0));
        lift.value.push(json::Value::fromDouble(1.0));
        lift.value.push(json::Value::fromDouble(0.0));
        stack.entities[2].overrides.push_back(lift);
        PropertyOverride lidName;
        lidName.target = {2};
        lidName.component = "Name";
        lidName.property = "value";
        lidName.value = json::Value::string("Stack Lid");
        stack.entities[2].overrides.push_back(lidName);
    }
    prefabs.add(kStackGuid, stack);
    SceneSerializer ser(reg, &prefabs);

    // Level instances the stack (id 100) and overrides the inner lid name again.
    SceneDocument level;
    level.kind = DocumentKind::Level;
    EntityRecord inst;
    inst.id = 100;
    inst.prefab = kStackGuid;
    PropertyOverride outer;
    outer.target = {6, 2}; // stack-local path: crate instance 6, entity 2 (lid)
    outer.component = "Name";
    outer.property = "value";
    outer.value = json::Value::string("Level Lid");
    inst.overrides.push_back(outer);
    level.entities.push_back(inst);

    ECSManager ecs;
    Scene scene(ecs);
    InstantiateResult r = ser.instantiate(level, scene);
    REQUIRE(r.ok);
    // 1 stack root + 2 crates x (root + lid) = 5 entities.
    CHECK(r.entities.size() == 5u);
    const Entity innerLid = r.entities.at({100, 6, 2});
    const Entity innerLid5 = r.entities.at({100, 5, 2});
    CHECK(ecs.tryGetComponent<Name>(innerLid)->value == "Level Lid"); // outer wins
    CHECK(ecs.tryGetComponent<Name>(innerLid5)->value == "Lid");
    CHECK(scene.transform(r.entities.at({100, 6}))->position() == glm::dvec3(0.0, 1.0, 0.0));
    CHECK(ecs.tryGetComponent<PrefabInstanceComponent>(r.entities.at({100}))->prefab == kStackGuid);
    CHECK(ecs.tryGetComponent<PrefabInstanceComponent>(r.entities.at({100, 6}))->prefab ==
          kCrateGuid);

    // Captured overrides are relative to the stack: only the outer edit shows.
    SceneDocument captured;
    REQUIRE(ser.capture(scene, DocumentKind::Level, "", captured));
    REQUIRE(captured.entities.size() == 1u);
    REQUIRE(captured.entities[0].overrides.size() == 1u);
    CHECK(captured.entities[0].overrides[0].target == (IdPath{6, 2}));
    const std::string text = writeSceneDocument(captured, &reg);
    SceneDocument reread;
    REQUIRE(readDoc(text, reread));
    ECSManager ecs2;
    Scene scene2(ecs2);
    REQUIRE(ser.instantiate(reread, scene2).ok);
    CHECK(captureText(ser, scene2, DocumentKind::Level, "") == text);

    // Editing a prefab propagates to instances that did not override the value.
    SceneDocument crate2 = makeCratePrefab();
    for (EntityRecord& rec : crate2.entities) {
        if (rec.id == 2) {
            rec.findComponent("Name")->properties.set("value", json::Value::string("New Lid"));
        }
    }
    prefabs.add(kCrateGuid, crate2);
    ECSManager ecs3;
    Scene scene3(ecs3);
    InstantiateResult r3 = ser.instantiate(reread, scene3);
    REQUIRE(r3.ok);
    CHECK(ecs3.tryGetComponent<Name>(r3.entities.at({100, 5, 2}))->value == "New Lid");
    CHECK(ecs3.tryGetComponent<Name>(r3.entities.at({100, 6, 2}))->value == "Level Lid");
}

TEST_CASE("m4-04 prefabs: cycles, missing prefabs and stale overrides are handled")
{
    const ComponentRegistry& reg = defaultComponentRegistry();
    InMemoryPrefabSource prefabs;
    // Self-referencing prefab.
    SceneDocument loop;
    loop.kind = DocumentKind::Prefab;
    EntityRecord root;
    root.id = 1;
    root.prefab = kStackGuid;
    loop.entities.push_back(root);
    prefabs.add(kStackGuid, loop);
    SceneSerializer ser(reg, &prefabs);

    SceneDocument level;
    EntityRecord inst;
    inst.id = 1;
    inst.prefab = kStackGuid;
    level.entities.push_back(inst);
    ECSManager ecs;
    Scene scene(ecs);
    InstantiateResult r = ser.instantiate(level, scene);
    CHECK(!r.ok);
    CHECK(r.error.find("cycle") != std::string::npos);
    CHECK(ecs.entityCount() == 0u); // nothing half-built left behind

    level.entities[0].prefab = assets::AssetGuid::parse("99999999-9999-4999-8999-999999999999");
    r = ser.instantiate(level, scene);
    CHECK(!r.ok);
    CHECK(r.error.find("not found") != std::string::npos);

    // Stale override: target 7 does not exist in the crate prefab.
    prefabs.add(kCrateGuid, makeCratePrefab());
    level.entities[0].prefab = kCrateGuid;
    PropertyOverride stale;
    stale.target = {7};
    stale.component = "Name";
    stale.property = "value";
    stale.value = json::Value::string("ghost");
    level.entities[0].overrides.push_back(stale);
    r = ser.instantiate(level, scene);
    REQUIRE(r.ok);
    CHECK(!r.warnings.empty());
    SceneDocument captured;
    REQUIRE(ser.capture(scene, DocumentKind::Level, "", captured));
    CHECK(captured.entities[0].overrides.empty()); // dropped on re-save
}

TEST_CASE("m4-04 prefabs: 2,000-entity level captures and reloads deterministically")
{
    const ComponentRegistry& reg = defaultComponentRegistry();
    InMemoryPrefabSource prefabs;
    prefabs.add(kCrateGuid, makeCratePrefab());
    SceneSerializer ser(reg, &prefabs);

    SceneDocument level;
    level.kind = DocumentKind::Level;
    level.name = "Big";
    for (std::uint64_t i = 1; i <= 1000; ++i) {
        EntityRecord inst;
        inst.id = i;
        inst.prefab = kCrateGuid;
        PropertyOverride po;
        po.target = {1};
        po.component = "Transform";
        po.property = "position";
        po.value = json::Value::array();
        po.value.push(json::Value::fromDouble(static_cast<double>(i) * 1.5));
        po.value.push(json::Value::fromDouble(0.0));
        po.value.push(json::Value::fromDouble(-static_cast<double>(i) * 0.25));
        inst.overrides.push_back(po);
        level.entities.push_back(inst);
    }
    ECSManager ecs;
    Scene scene(ecs);
    const auto t0 = std::chrono::steady_clock::now();
    REQUIRE(ser.instantiate(level, scene).ok);
    const auto t1 = std::chrono::steady_clock::now();
    const std::string text = captureText(ser, scene, DocumentKind::Level, "Big");
    const auto t2 = std::chrono::steady_clock::now();
    CHECK(ecs.entityCount() == 2000u);
    SceneDocument reread;
    REQUIRE(readDoc(text, reread));
    ECSManager ecs2;
    Scene scene2(ecs2);
    REQUIRE(ser.instantiate(reread, scene2).ok);
    CHECK(captureText(ser, scene2, DocumentKind::Level, "Big") == text);
    std::printf("  2,000 entities: instantiate %.1f ms, capture %.1f ms, %zu bytes\n",
                std::chrono::duration<double, std::milli>(t1 - t0).count(),
                std::chrono::duration<double, std::milli>(t2 - t1).count(), text.size());
}
