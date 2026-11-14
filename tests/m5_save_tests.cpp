// tests/m5_save_tests.cpp
// M5-09: save system — versioned snapshots of reflected state.
#include "gameplay/save_system.h"

#include "core/Scene.h"
#include "scene/components.h"
#include "scene/reflection.h"
#include "testing_framework.h"

#include <filesystem>
#include <fstream>

using namespace ge;
using namespace ge::gameplay;

namespace
{

// A registry with the built-in components, which is what a level uses.
const scene::ComponentRegistry& registry()
{
    return scene::defaultComponentRegistry();
}

// A scene with a small hierarchy and a few components.
struct SaveFixture {
    ECSManager ecs;
    Scene scene{ecs};
    Entity root;
    Entity child;
    Entity light;

    SaveFixture()
    {
        root = scene.createEntity("Root");
        scene.transform(root)->setPosition(glm::dvec3(1.0, 2.0, 3.0));
        scene.transform(root)->setEulerAngles(glm::vec3(0.1f, 0.2f, 0.3f));

        child = scene.createEntity("Child");
        scene.transform(child)->setPosition(glm::dvec3(0.5, 0.0, 0.0));
        scene.setParent(child, root);

        light = scene.createEntity("Light");
        LightComponent lightComponent;
        lightComponent.type = LightType::Spot;
        lightComponent.color = glm::vec3(1.0f, 0.5f, 0.25f);
        lightComponent.intensity = 4.5f;
        ecs.addComponent<LightComponent>(light, lightComponent);
        scene.transform(light)->setPosition(glm::dvec3(0.0, 5.0, 0.0));

        scene.updateTransforms();
    }
};

SavedGameplayState makeGameplayState()
{
    SavedGameplayState state;
    state.gameState = GameState::Playing;
    state.score = 1250;
    state.kills = 7;
    state.deaths = 2;
    state.playerYaw = 0.75f;
    state.playerPitch = -0.25f;
    state.activeWeapon = 1;
    state.playTimeSeconds = 92.5f;
    state.weapons.push_back({"Rifle", 18, 60});
    state.weapons.push_back({"Shotgun", 4, 12});
    state.collectedPickups = {0, 3};
    state.deadAgents = {5};
    return state;
}

} // namespace

// ---------------------------------------------------------------------------
// Capture and restore
// ---------------------------------------------------------------------------
TEST_CASE("m5-09 a scene captures into a save and restores into a new scene")
{
    SaveFixture source;
    const SaveGame save = captureSave(source.scene, registry(), makeGameplayState(), "test level");

    CHECK(save.formatVersion == kSaveFormatVersion);
    CHECK(save.label == "test level");
    CHECK(save.entities.size() == 3);
    CHECK(save.timestamp > 0);

    // Restore into a fresh scene.
    ECSManager targetEcs;
    Scene target(targetEcs);
    LoadReport report;
    std::string error;
    REQUIRE(restoreSave(save, target, registry(), &report, &error));
    CHECK(error.empty());
    CHECK(report.entitiesLoaded == 3);
    CHECK(report.sourceVersion == kSaveFormatVersion);
    CHECK(target.entityCount() == 3);

    // The hierarchy survived.
    bool foundChild = false;
    bool foundRoot = false;
    const std::size_t capacity = targetEcs.capacity();
    for (EntityIndex index = 0; index < capacity; ++index) {
        const Entity entity = targetEcs.findEntity(index);
        if (!entity.isValid()) {
            continue;
        }
        const Name* name = targetEcs.tryGetComponent<Name>(entity);
        if (name == nullptr) {
            continue;
        }
        if (name->value == "Root") {
            foundRoot = true;
            // The root's transform survived.
            const Transform* transform = target.transform(entity);
            REQUIRE(transform != nullptr);
            CHECK(std::abs(transform->position().x - 1.0) < 1e-4);
            CHECK(std::abs(transform->position().y - 2.0) < 1e-4);
            CHECK(std::abs(transform->position().z - 3.0) < 1e-4);
        }
        if (name->value == "Child") {
            foundChild = true;
            // The child is parented to the root.
            const Hierarchy* hierarchy = targetEcs.tryGetComponent<Hierarchy>(entity);
            REQUIRE(hierarchy != nullptr);
            CHECK(hierarchy->parent != kInvalidEntityIndex);
        }
    }
    CHECK(foundRoot);
    CHECK(foundChild);
}

TEST_CASE("m5-09 a light component's values survive the round trip")
{
    SaveFixture source;
    const SaveGame save = captureSave(source.scene, registry(), {});
    ECSManager targetEcs;
    Scene target(targetEcs);
    REQUIRE(restoreSave(save, target, registry()));

    bool found = false;
    const std::size_t capacity = targetEcs.capacity();
    for (EntityIndex index = 0; index < capacity; ++index) {
        const Entity entity = targetEcs.findEntity(index);
        if (!entity.isValid()) {
            continue;
        }
        const LightComponent* light = targetEcs.tryGetComponent<LightComponent>(entity);
        if (light == nullptr) {
            continue;
        }
        found = true;
        CHECK(light->type == LightType::Spot);
        CHECK(std::abs(light->color.x - 1.0f) < 1e-5f);
        CHECK(std::abs(light->color.y - 0.5f) < 1e-5f);
        CHECK(std::abs(light->intensity - 4.5f) < 1e-5f);
    }
    CHECK(found);
}

TEST_CASE("m5-09 gameplay state survives the round trip")
{
    SaveFixture source;
    const SaveGame save = captureSave(source.scene, registry(), makeGameplayState());

    ECSManager targetEcs;
    Scene target(targetEcs);
    REQUIRE(restoreSave(save, target, registry()));

    // The gameplay state is in the save itself.
    CHECK(save.gameplay.score == 1250);
    CHECK(save.gameplay.kills == 7);
    CHECK(save.gameplay.deaths == 2);
    CHECK(save.gameplay.activeWeapon == 1);
    CHECK(std::abs(save.gameplay.playTimeSeconds - 92.5f) < 1e-4f);
    REQUIRE(save.gameplay.weapons.size() == 2);
    CHECK(save.gameplay.weapons[0].name == "Rifle");
    CHECK(save.gameplay.weapons[0].ammoInMagazine == 18);
    CHECK(save.gameplay.weapons[1].name == "Shotgun");
    CHECK(save.gameplay.collectedPickups.size() == 2);
    CHECK(save.gameplay.deadAgents.size() == 1);

    // And it survives a JSON round trip.
    const std::string text = save.toJson();
    SaveGame parsed;
    std::string error;
    REQUIRE(SaveGame::fromJson(text, parsed, &error));
    CHECK(parsed.gameplay.score == 1250);
    CHECK(parsed.gameplay.kills == 7);
    CHECK(parsed.gameplay.weapons.size() == 2);
    CHECK(parsed.gameplay.collectedPickups.size() == 2);
}

TEST_CASE("m5-09 a save round-trips through JSON byte-identically")
{
    SaveFixture source;
    const SaveGame save = captureSave(source.scene, registry(), makeGameplayState(), "level");

    const std::string first = save.toJson();
    SaveGame parsed;
    std::string error;
    REQUIRE(SaveGame::fromJson(first, parsed, &error));
    const std::string second = parsed.toJson();

    // Canonical output: saving the same world twice is byte-equal, which is what
    // makes a save diffable and a corruption detectable.
    CHECK(first == second);
}

TEST_CASE("m5-09 restoring replaces the existing world rather than merging")
{
    SaveFixture source;
    const SaveGame save = captureSave(source.scene, registry(), {});

    // A target scene with its own entities.
    ECSManager targetEcs;
    Scene target(targetEcs);
    target.createEntity("Existing1");
    target.createEntity("Existing2");
    REQUIRE(target.entityCount() == 2);

    REQUIRE(restoreSave(save, target, registry()));
    // The two existing entities are gone; only the save's three remain.
    CHECK(target.entityCount() == 3);

    bool foundExisting = false;
    const std::size_t capacity = targetEcs.capacity();
    for (EntityIndex index = 0; index < capacity; ++index) {
        const Entity entity = targetEcs.findEntity(index);
        if (!entity.isValid()) {
            continue;
        }
        const Name* name = targetEcs.tryGetComponent<Name>(entity);
        if (name != nullptr && name->value.rfind("Existing", 0) == 0) {
            foundExisting = true;
        }
    }
    CHECK(!foundExisting);
}

// ---------------------------------------------------------------------------
// Versioning
// ---------------------------------------------------------------------------
TEST_CASE("m5-09 an unsupported save version is refused with a reason")
{
    SaveFixture source;
    SaveGame save = captureSave(source.scene, registry(), {});

    // A save from the future.
    save.formatVersion = kSaveFormatVersion + 1;
    const std::string text = save.toJson();
    SaveGame parsed;
    std::string error;
    CHECK(!SaveGame::fromJson(text, parsed, &error));
    CHECK(!error.empty());

    // A save from before the supported range.
    save.formatVersion = 0;
    error.clear();
    CHECK(!SaveGame::fromJson(save.toJson(), parsed, &error));
    CHECK(!error.empty());
}

TEST_CASE("m5-09 a non-save file is refused")
{
    SaveGame parsed;
    std::string error;
    CHECK(!SaveGame::fromJson("{\"format\":\"something.else\"}", parsed, &error));
    CHECK(!error.empty());

    error.clear();
    CHECK(!SaveGame::fromJson("not json at all", parsed, &error));
    CHECK(!error.empty());

    error.clear();
    CHECK(!SaveGame::fromJson("", parsed, &error));
    CHECK(!error.empty());
}

TEST_CASE("m5-09 an unknown component is skipped with a warning, not a failure")
{
    SaveFixture source;
    SaveGame save = captureSave(source.scene, registry(), {});

    // Add a component this build does not know.
    SavedEntity::SavedComponent unknown;
    unknown.type = "FutureComponent";
    unknown.version = 1;
    unknown.properties = json::Value::object();
    save.entities[0].components.push_back(unknown);

    ECSManager targetEcs;
    Scene target(targetEcs);
    LoadReport report;
    REQUIRE(restoreSave(save, target, registry(), &report));
    CHECK(report.componentsSkipped == 1);
    CHECK(!report.warnings.empty());
}

TEST_CASE("m5-09 a component newer than this build is refused")
{
    SaveFixture source;
    SaveGame save = captureSave(source.scene, registry(), {});

    // Claim the first component is from a newer build.
    REQUIRE(!save.entities[0].components.empty());
    save.entities[0].components[0].version = 999;

    ECSManager targetEcs;
    Scene target(targetEcs);
    std::string error;
    CHECK(!restoreSave(save, target, registry(), nullptr, &error));
    CHECK(!error.empty());
}

// ---------------------------------------------------------------------------
// Files
// ---------------------------------------------------------------------------
TEST_CASE("m5-09 a save writes to a file and reads back")
{
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "ge_m5_save_test.gesave";
    std::filesystem::remove(path);

    SaveFixture source;
    const SaveGame save = captureSave(source.scene, registry(), makeGameplayState(), "file test");

    std::string error;
    REQUIRE(writeSaveFile(path, save, &error));
    CHECK(error.empty());
    CHECK(std::filesystem::exists(path));

    SaveGame loaded;
    REQUIRE(readSaveFile(path, loaded, &error));
    CHECK(loaded.label == "file test");
    CHECK(loaded.entities.size() == 3);
    CHECK(loaded.gameplay.score == 1250);

    // The temporary file was renamed away, not left behind.
    CHECK(!std::filesystem::exists(path.string() + ".tmp"));

    std::filesystem::remove(path);
}

TEST_CASE("m5-09 reading a missing file fails with a reason")
{
    SaveGame save;
    std::string error;
    CHECK(!readSaveFile("/nonexistent/path/save.gesave", save, &error));
    CHECK(!error.empty());
}

TEST_CASE("m5-09 writing to an unwritable path fails with a reason")
{
    SaveFixture source;
    const SaveGame save = captureSave(source.scene, registry(), {});
    std::string error;
    CHECK(!writeSaveFile("/nonexistent/directory/save.gesave", save, &error));
    CHECK(!error.empty());
}

// ---------------------------------------------------------------------------
// Save slots
// ---------------------------------------------------------------------------
TEST_CASE("m5-09 save slots write, list, read and erase")
{
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "ge_m5_slots_test";
    std::error_code errorCode;
    std::filesystem::remove_all(directory, errorCode);

    SaveSlots slots(directory);
    CHECK(slots.list().empty());

    SaveFixture source;
    const SaveGame save = captureSave(source.scene, registry(), makeGameplayState(), "slot one");
    std::string error;
    REQUIRE(slots.write(1, save, &error));
    CHECK(error.empty());
    CHECK(slots.exists(1));
    CHECK(!slots.exists(2));

    // A second slot.
    SaveGame second = save;
    second.label = "slot two";
    second.gameplay.playTimeSeconds = 200.0f;
    REQUIRE(slots.write(2, second));

    const std::vector<SaveSlots::SlotInfo> listed = slots.list();
    REQUIRE(listed.size() == 2);
    CHECK(listed[0].index == 1);
    CHECK(listed[0].label == "slot one");
    CHECK(listed[0].formatVersion == kSaveFormatVersion);
    CHECK(listed[0].entityCount == 3);
    CHECK(listed[1].index == 2);
    CHECK(listed[1].label == "slot two");
    CHECK(std::abs(listed[1].playTimeSeconds - 200.0f) < 1e-4f);

    // Reading a slot returns the save.
    SaveGame loaded;
    REQUIRE(slots.read(1, loaded, &error));
    CHECK(loaded.label == "slot one");

    // Erasing removes it.
    CHECK(slots.erase(1));
    CHECK(!slots.exists(1));
    CHECK(slots.list().size() == 1);

    std::filesystem::remove_all(directory, errorCode);
}

TEST_CASE("m5-09 a corrupt slot is listed as unreadable rather than hidden")
{
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "ge_m5_corrupt_test";
    std::error_code errorCode;
    std::filesystem::remove_all(directory, errorCode);
    std::filesystem::create_directories(directory, errorCode);

    // A file with the right name but garbage content.
    {
        std::ofstream out(directory / "save1.gesave");
        out << "this is not a save";
    }

    SaveSlots slots(directory);
    const std::vector<SaveSlots::SlotInfo> listed = slots.list();
    REQUIRE(listed.size() == 1);
    CHECK(listed[0].index == 1);
    CHECK(listed[0].formatVersion == 0);
    CHECK(listed[0].label == "<unreadable>");

    std::filesystem::remove_all(directory, errorCode);
}

TEST_CASE("m5-09 a slot path is derived from the index")
{
    SaveSlots slots("/tmp/ge_slots");
    const std::filesystem::path path = slots.pathFor(3);
    CHECK(path.filename().string() == "save3.gesave");
}

// ---------------------------------------------------------------------------
// Robustness
// ---------------------------------------------------------------------------
TEST_CASE("m5-09 an empty scene saves and restores")
{
    ECSManager ecs;
    Scene scene(ecs);
    const SaveGame save = captureSave(scene, registry(), {});
    CHECK(save.entities.empty());

    ECSManager targetEcs;
    Scene target(targetEcs);
    LoadReport report;
    REQUIRE(restoreSave(save, target, registry(), &report));
    CHECK(report.entitiesLoaded == 0);
    CHECK(target.entityCount() == 0);
}

TEST_CASE("m5-09 a malformed entity record is refused")
{
    SaveFixture source;
    SaveGame save = captureSave(source.scene, registry(), {});

    // An entity with no index.
    json::Value root;
    REQUIRE(json::parse(save.toJson(), root));
    json::Value* entities = root.find("entities");
    REQUIRE(entities != nullptr);
    REQUIRE(entities->size() > 0);
    entities->items()[0].erase("index");

    SaveGame parsed;
    std::string error;
    CHECK(!SaveGame::fromJson(json::write(root), parsed, &error));
    CHECK(!error.empty());
}

TEST_CASE("m5-09 a component missing its version is refused")
{
    SaveFixture source;
    SaveGame save = captureSave(source.scene, registry(), {});

    json::Value root;
    REQUIRE(json::parse(save.toJson(), root));
    json::Value* entities = root.find("entities");
    REQUIRE(entities != nullptr);
    json::Value* components = entities->items()[0].find("components");
    REQUIRE(components != nullptr);
    REQUIRE(components->size() > 0);
    components->items()[0].erase("version");

    SaveGame parsed;
    std::string error;
    CHECK(!SaveGame::fromJson(json::write(root), parsed, &error));
    CHECK(!error.empty());
}

TEST_CASE("m5-09 a save with no entities array is refused")
{
    SaveGame parsed;
    std::string error;
    CHECK(!SaveGame::fromJson("{\"format\":\"ge.save\",\"version\":1}", parsed, &error));
    CHECK(!error.empty());
}
