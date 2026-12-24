// tests/m7_open_world_tests.cpp
// M7-10 missions/checkpoints, map rendering, and full-world save/load.
#include "core/Scene.h"
#include "gameplay/mission.h"
#include "gameplay/open_world_save.h"
#include "physics/physics_world.h"
#include "physics/vehicle.h"
#include "testing_framework.h"
#include "world/environment.h"
#include "world/population.h"
#include "world/world_map.h"

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <memory>
#include <string>

using namespace ge;
using namespace ge::gameplay;

namespace
{

MissionDefinition makeMission()
{
    MissionDefinition mission;
    mission.id = "delivery";
    mission.name = "Deliver the package";
    mission.timeLimitSeconds = 120.0f;
    MissionCheckpoint first;
    first.id = "start";
    first.position = glm::dvec3(0.0);
    first.radius = 5.0f;
    mission.checkpoints.push_back(first);
    MissionCheckpoint second;
    second.id = "drop";
    second.position = glm::dvec3(50.0, 0.0, 0.0);
    second.radius = 5.0f;
    mission.checkpoints.push_back(second);
    MissionObjective reach;
    reach.id = "reach-drop";
    reach.type = ObjectiveType::Reach;
    reach.target = second.position;
    reach.radius = 5.0f;
    mission.objectives.push_back(reach);
    MissionObjective kills;
    kills.id = "clear";
    kills.type = ObjectiveType::KillCount;
    kills.requiredCount = 2;
    mission.objectives.push_back(kills);
    return mission;
}

} // namespace

TEST_CASE("M7-10 missions track checkpoints, objectives, time limits and save state")
{
    MissionSystem missions;
    missions.registerMission(makeMission());
    REQUIRE(missions.startMission("delivery"));
    CHECK(missions.hasActiveMission());
    CHECK(missions.runtime().status == MissionStatus::Active);

    missions.update(1.0f / 60.0f, glm::dvec3(1.0, 0.0, 0.0));
    CHECK(missions.runtime().checkpointsVisited == 1);
    missions.notifyKill();
    missions.notifyKill();
    missions.notifyKill();
    CHECK(missions.runtime().definition.objectives[1].currentCount == 2);
    missions.update(1.0f / 60.0f, glm::dvec3(50.0, 0.0, 0.0));
    CHECK(missions.runtime().status == MissionStatus::Completed);
    CHECK(missions.runtime().checkpointsVisited == 2);

    const MissionSaveState saved = missions.captureState();
    MissionSystem restored;
    restored.registerMission(makeMission());
    std::string error;
    REQUIRE(restored.restoreState(saved, &error));
    CHECK(restored.runtime().status == MissionStatus::Completed);
    CHECK(restored.runtime().definition.objectives[1].currentCount == 2);
    CHECK(restored.runtime().definition.checkpoints[1].visited);

    // A time limit is a failure, not a silent completion.
    MissionSystem timed;
    MissionDefinition shortMission = makeMission();
    shortMission.timeLimitSeconds = 1.0f;
    timed.registerMission(shortMission);
    REQUIRE(timed.startMission("delivery"));
    timed.update(2.0f, glm::dvec3(0.0));
    CHECK(timed.runtime().status == MissionStatus::Failed);

    MissionSystem missing;
    MissionSaveState bad = saved;
    bad.missionId = "unknown";
    CHECK(!missing.restoreState(bad, &error));
}

TEST_CASE("M7-10 world map reveals terrain, renders markers and round-trips fog")
{
    world::WorldMapConfig config;
    config.boundsMin = glm::dvec3(-100.0, -10.0, -100.0);
    config.boundsMax = glm::dvec3(100.0, 50.0, 100.0);
    config.worldResolution = 64;
    config.minimapResolution = 48;
    config.explorationResolution = 32;
    config.revealRadiusMeters = 30.0f;
    world::WorldMap map(config);
    map.setHeightProvider([](const glm::dvec3& world) {
        return static_cast<float>(std::sin(world.x * 0.05) * 10.0);
    });
    map.setRoadProvider([](const glm::dvec3& world) { return std::abs(world.z) < 4.0; });
    map.reveal(glm::dvec3(0.0), 25.0f);
    CHECK(map.revealedCells() > 0);
    CHECK(map.isRevealedAt(glm::dvec3(0.0)));
    CHECK(!map.isRevealedAt(glm::dvec3(90.0, 0.0, 90.0)));

    map.addMarker({world::MapMarkerType::Mission, glm::dvec3(10.0, 0.0, 10.0), "mission", 2.0f});
    map.addMarker(
        {world::MapMarkerType::PointOfInterest, glm::dvec3(-20.0, 0.0, 10.0), "poi", 1.0f});
    const world::MapImage worldImage = map.renderWorldMap();
    CHECK(worldImage.width == 64);
    CHECK(worldImage.height == 64);
    CHECK(worldImage.rgba.size() == std::size_t{64} * 64 * 4);
    const world::MapImage minimap =
        map.renderMinimap(glm::dvec3(0.0), 50.0f, glm::dvec3(2.0, 0.0, 2.0));
    CHECK(minimap.width == 48);
    CHECK(minimap.height == 48);
    CHECK(minimap.rgba.size() == std::size_t{48} * 48 * 4);
    bool brightPixel = false;
    for (std::size_t i = 0; i < minimap.rgba.size(); i += 4) {
        if (minimap.rgba[i] > 200 && minimap.rgba[i + 1] > 200) {
            brightPixel = true;
            break;
        }
    }
    CHECK(brightPixel); // player marker

    const std::uint64_t hash = map.stateHash();
    const world::WorldMap::SavedState saved = map.captureState();
    world::WorldMap copy(config);
    copy.restoreState(saved);
    CHECK(copy.stateHash() == hash);
    CHECK(copy.isRevealedAt(glm::dvec3(0.0)));
    map.resetExploration();
    CHECK(map.revealedCells() == 0);
}

TEST_CASE(
    "M7-10 full-world save round-trips scene, environment, population, mission, vehicle and origin")
{
    scene::ComponentRegistry& registry = scene::defaultComponentRegistry();
    ECSManager ecs;
    Scene scene(ecs);
    SceneEntityId id;
    id.path = {42};
    const Entity entity = scene.createEntity("hero");
    ecs.addComponent<SceneEntityId>(entity, id);
    scene.transform(entity)->setPosition(glm::dvec3(12.0, 3.0, -4.0));
    scene.updateTransforms();

    world::EnvironmentConfig environmentConfig;
    environmentConfig.startingHour = 14.0f;
    environmentConfig.paused = true;
    world::EnvironmentSystem environment(environmentConfig);
    environment.setWeatherPreset("Rain", 0.0f);
    environment.update(1.0f);

    world::PopulationConfig populationConfig;
    populationConfig.targetPedestrians = 0;
    populationConfig.targetVehicles = 0;
    populationConfig.spawnBudgetPerFrame = 0;
    world::PopulationSystem population(populationConfig);
    population.setSeed(777);
    REQUIRE(population.spawnPedestrian(glm::dvec3(5.0, 0.0, 1.0)) != 0);
    REQUIRE(population.spawnVehicle(glm::dvec3(8.0, 0.0, 1.0)) != 0);

    MissionSystem mission;
    mission.registerMission(makeMission());
    REQUIRE(mission.startMission("delivery"));
    mission.update(1.0f / 60.0f, glm::dvec3(0.0));
    mission.notifyKill();

    world::WorldOrigin origin;
    origin.reset(glm::dvec3(100.0, 0.0, 200.0));

    physics::PhysicsWorldConfig physicsConfig;
    physicsConfig.workerThreads = 1;
    physics::PhysicsWorld physics(physicsConfig);
    physics::Vehicle vehicle(physics);
    REQUIRE(vehicle.spawn(glm::dvec3(1.0, 1.0, 2.0), 0.25f));

    OpenWorldCaptureInput capture;
    capture.scene = &scene;
    capture.registry = &registry;
    capture.gameplay.playerYaw = 1.0f;
    capture.environment = &environment;
    capture.population = &population;
    capture.mission = &mission;
    capture.origin = &origin;
    capture.vehicles = {&vehicle};
    capture.loadedCells = {{0, 0}, {1, -1}};
    capture.label = "test-save";
    capture.timestamp = 123456789;
    const OpenWorldSave save = captureOpenWorld(capture);
    CHECK(save.version == kOpenWorldSaveVersion);
    CHECK(save.loadedCells.size() == 2);
    CHECK(save.hasEnvironment);
    CHECK(save.hasPopulation);
    CHECK(save.hasMission);
    CHECK(save.vehicles.size() == 1);

    const std::string json = save.toJson();
    OpenWorldSave parsed;
    std::string error;
    REQUIRE(OpenWorldSave::fromJson(json, parsed, &error));
    CHECK(parsed.toJson() == json);
    CHECK(parsed.scene.entities.size() == save.scene.entities.size());

    // Mutate everything, then restore and compare the state hashes.
    const std::uint64_t envHash = environment.stateHash();
    const std::uint64_t populationHash = population.stateHash();
    environment.setTimeOfDay(2.0f);
    population.despawnPedestrian(population.pedestrians()[0].id);
    mission.abandonMission();
    origin.reset(glm::dvec3(0.0));
    scene.transform(entity)->setPosition(glm::dvec3(-100.0));

    OpenWorldRestoreInput restore;
    restore.scene = &scene;
    restore.registry = &registry;
    restore.environment = &environment;
    restore.population = &population;
    restore.mission = &mission;
    restore.origin = &origin;
    restore.vehicles = {&vehicle};
    REQUIRE(restoreOpenWorld(parsed, restore, &error));
    CHECK(environment.stateHash() == envHash);
    CHECK(population.stateHash() == populationHash);
    CHECK(mission.runtime().status == MissionStatus::Active);
    CHECK(mission.runtime().definition.objectives[1].currentCount == 1);
    CHECK(origin.offset() == glm::dvec3(100.0, 0.0, 200.0));
    CHECK(scene.entityCount() == 1);
    const Entity restoredEntity = ecs.findEntity(entity.index());
    REQUIRE(restoredEntity.isValid());
    CHECK(scene.transform(restoredEntity)->position() == glm::dvec3(12.0, 3.0, -4.0));
    CHECK(population.pedestrians().size() == 1);
    CHECK(population.vehicles().size() == 1);
    CHECK(vehicle.isSpawned());
    CHECK(std::abs(vehicle.state().position.x - 1.0) < 0.01);

    std::string badError;
    OpenWorldSave bad = parsed;
    bad.version = 999;
    CHECK(!restoreOpenWorld(bad, restore, &badError));
    CHECK(!badError.empty());
}
