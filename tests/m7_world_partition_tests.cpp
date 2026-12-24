// tests/m7_world_partition_tests.cpp
// M7-01 world partition and M7-02 origin handling.
#include "assets/cooked_formats.h"
#include "core/Camera.h"
#include "core/Scene.h"
#include "core/job_system.h"
#include "physics/physics_world.h"
#include "scene/cooked_scene.h"
#include "scene/reflection.h"
#include "testing_framework.h"
#include "world/origin.h"
#include "world/world_partition.h"

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>
#include <vector>

using namespace ge;
using namespace ge::world;

namespace
{

std::shared_ptr<assets::CookedLevelData> makeLevel(const std::string& name)
{
    scene::ComponentRegistry& registry = scene::defaultComponentRegistry();
    ECSManager ecs;
    Scene source(ecs);
    Entity root = source.createEntity(name);
    source.ecs().addComponent<Name>(root, Name{name + "-entity"});
    source.ecs().addComponent<SceneEntityId>(root, SceneEntityId{{1}});
    Transform* transform = source.transform(root);
    REQUIRE(transform != nullptr);
    transform->setPosition(glm::dvec3(12.0, 3.0, -4.0));
    source.updateTransforms();

    auto level = std::make_shared<assets::CookedLevelData>();
    level->guid = assets::AssetGuid::fromPathDeterministic("levels/" + name + ".level");
    level->name = name;
    std::string error;
    REQUIRE(scene::flattenSceneToCookedTable(source, registry, level->entities, &error));
    REQUIRE(level->entities.size() == 1);
    return level;
}

std::vector<std::uint8_t> cookedBytes(const assets::CookedLevelData& level)
{
    return level.serialize();
}

std::size_t loadedCellCount(const WorldPartition& partition)
{
    std::size_t n = 0;
    for (const auto& [coord, cell] : partition.cells()) {
        (void)coord;
        if (cell.state == CellState::Loaded) {
            ++n;
        }
    }
    return n;
}

} // namespace

TEST_CASE("M7-01 cell coordinates and file naming are stable")
{
    CHECK(cellFromWorld(glm::dvec3(0.0, 0.0, 0.0), 256.0) == (CellCoord{0, 0}));
    CHECK(cellFromWorld(glm::dvec3(-0.1, 0.0, -0.1), 256.0) == (CellCoord{-1, -1}));
    CHECK(cellFromWorld(glm::dvec3(255.9, 0.0, 512.5), 256.0) == (CellCoord{0, 2}));
    CHECK(cellCenter(CellCoord{1, 2}, 256.0) == glm::dvec3(384.0, 0.0, 640.0));
    CHECK(cellFileName(CellCoord{-3, 7}) == "cell_-3_7.gelevel");
    CHECK(std::string(cellStateName(CellState::Loading)) == "Loading");
}

TEST_CASE("M7-01 partition streams cells around the focus and unloads behind")
{
    JobSystem jobs(2);
    auto source = std::make_shared<InMemoryWorldCellSource>();
    const auto level = makeLevel("cell");
    for (int z = -4; z <= 4; ++z) {
        for (int x = -4; x <= 4; ++x) {
            source->setCell({x, z}, cookedBytes(*level));
        }
    }

    WorldPartitionConfig config;
    config.cellSize = 100.0;
    config.loadRadius = 149.0;
    config.unloadRadius = 220.0;
    config.maxInFlightLoads = 3;
    config.maxLoadsIssuedPerFrame = 8;
    config.maxCompletionsPerFrame = 8;
    config.maxUnloadsPerFrame = 8;
    config.mainThreadBudgetMs = 100.0;
    WorldPartition partition(jobs, config);
    partition.setSource(source);

    StreamingFocus focus;
    focus.position = glm::dvec3(50.0, 0.0, 50.0);
    partition.setFocus(focus);
    partition.flush();

    CHECK(loadedCellCount(partition) == 9);
    CHECK(partition.findCell(CellCoord{0, 0}) != nullptr);
    CHECK(partition.findCell(CellCoord{-1, -1}) != nullptr);
    CHECK(partition.findCell(CellCoord{1, 1}) != nullptr);
    const WorldCell* originCell = partition.findCell(CellCoord{0, 0});
    REQUIRE(originCell != nullptr);
    CHECK(originCell->state == CellState::Loaded);
    CHECK(partition.stats().cellsLoaded == 9);
    CHECK(partition.stats().residentBytes > 0);

    focus.position = glm::dvec3(350.0, 0.0, 50.0);
    partition.setFocus(focus);
    partition.flush();

    CHECK(partition.findCell(CellCoord{-1, 0}) == nullptr);
    const WorldCell* newCell = partition.findCell(CellCoord{3, 0});
    REQUIRE(newCell != nullptr);
    CHECK(newCell->state == CellState::Loaded);
    CHECK(partition.stats().cellsUnloaded >= 1);
    CHECK(loadedCellCount(partition) >= 6);
}

TEST_CASE("M7-01 velocity look-ahead loads cells before the player arrives")
{
    JobSystem jobs(2);
    auto source = std::make_shared<InMemoryWorldCellSource>();
    const auto level = makeLevel("ahead");
    for (int z = -1; z <= 24; ++z) {
        source->setCell({0, z}, cookedBytes(*level));
    }
    WorldPartitionConfig config;
    config.cellSize = 100.0;
    config.loadRadius = 120.0;
    config.unloadRadius = 180.0;
    config.velocityLookAheadSeconds = 2.0;
    config.maxInFlightLoads = 4;
    config.maxLoadsIssuedPerFrame = 16;
    config.maxCompletionsPerFrame = 16;
    config.mainThreadBudgetMs = 100.0;
    WorldPartition partition(jobs, config);
    partition.setSource(source);

    StreamingFocus focus;
    focus.position = glm::dvec3(50.0, 0.0, 50.0);
    focus.velocity = glm::dvec3(0.0, 0.0, 1000.0); // 2 km ahead in 2 s
    partition.setFocus(focus);
    partition.flush();

    CHECK(partition.findCell(CellCoord{0, 0}) != nullptr);
    const WorldCell* ahead = partition.findCell(CellCoord{0, 20});
    REQUIRE(ahead != nullptr);
    CHECK(ahead->state == CellState::Loaded);
}

TEST_CASE("M7-01 per-frame main-thread budgets defer completions and unloads")
{
    JobSystem jobs(2);
    auto source = std::make_shared<InMemoryWorldCellSource>();
    const auto level = makeLevel("budget");
    for (int z = -3; z <= 3; ++z) {
        for (int x = -3; x <= 3; ++x) {
            source->setCell({x, z}, cookedBytes(*level));
        }
    }
    WorldPartitionConfig config;
    config.cellSize = 100.0;
    config.loadRadius = 400.0;
    config.unloadRadius = 500.0;
    config.maxInFlightLoads = 16;
    config.maxLoadsIssuedPerFrame = 16;
    config.maxCompletionsPerFrame = 2;
    config.maxUnloadsPerFrame = 1;
    config.mainThreadBudgetMs = 50.0;
    WorldPartition partition(jobs, config);
    partition.setSource(source);

    StreamingFocus focus;
    focus.position = glm::dvec3(50.0, 0.0, 50.0);
    partition.setFocus(focus);
    partition.update(1.0 / 60.0);
    jobs.waitIdle();
    partition.update(1.0 / 60.0); // at most two completions this frame

    CHECK(partition.stats().deferredCompletions > 0);
    CHECK(loadedCellCount(partition) <= 2);
    CHECK(partition.stats().lastMainThreadMs <= 55.0);

    partition.flush();
    CHECK(partition.stats().deferredCompletions > 0);

    // Move away and verify the unload count cap holds for one frame.
    focus.position = glm::dvec3(2000.0, 0.0, 50.0);
    partition.setFocus(focus);
    partition.update(1.0 / 60.0);
    CHECK(partition.stats().cellsUnloaded <= 1);
}

TEST_CASE("M7-01 failed cells report an error and retry when the source recovers")
{
    JobSystem jobs(2);
    WorldPartitionConfig config;
    config.cellSize = 100.0;
    config.loadRadius = 50.0;
    config.unloadRadius = 100.0;
    config.failedRetrySeconds = 0.0;
    config.maxInFlightLoads = 2;
    config.maxLoadsIssuedPerFrame = 4;
    config.mainThreadBudgetMs = 100.0;
    WorldPartition partition(jobs, config);

    auto sharedSource = std::make_shared<InMemoryWorldCellSource>();
    partition.setSource(sharedSource);
    std::string failure;
    partition.setOnCellFailed([&](const WorldCell& cell) { failure = cell.error; });

    StreamingFocus focus;
    focus.position = glm::dvec3(0.0, 0.0, 0.0);
    partition.setFocus(focus);
    partition.flush();

    CHECK(partition.stats().loadFailures >= 1);
    CHECK(!failure.empty());
    const WorldCell* failed = partition.findCell(CellCoord{0, 0});
    REQUIRE(failed != nullptr);
    CHECK(failed->state == CellState::Failed);

    sharedSource->setCell(CellCoord{0, 0}, cookedBytes(*makeLevel("recovered")));
    partition.requestCell(CellCoord{0, 0});
    partition.setFocus(focus);
    partition.update(0.0);
    jobs.waitIdle();
    partition.flush();
    const WorldCell* recovered = partition.findCell(CellCoord{0, 0});
    REQUIRE(recovered != nullptr);
    CHECK(recovered->state == CellState::Loaded);
}

TEST_CASE("M7-01 scene binder instantiates cooked cell entities and destroys them")
{
    JobSystem jobs(2);
    auto source = std::make_shared<InMemoryWorldCellSource>();
    source->setCell(CellCoord{0, 0}, cookedBytes(*makeLevel("binder")));

    WorldPartitionConfig config;
    config.cellSize = 100.0;
    config.loadRadius = 50.0;
    config.unloadRadius = 100.0;
    config.maxInFlightLoads = 1;
    config.maxCompletionsPerFrame = 2;
    config.mainThreadBudgetMs = 100.0;
    WorldPartition partition(jobs, config);
    partition.setSource(source);

    ECSManager ecs;
    Scene scene(ecs);
    WorldCellSceneBinder binder(scene, scene::defaultComponentRegistry());
    partition.setOnCellLoaded([&](const WorldCell& cell) {
        std::string error;
        CHECK(binder.onCellLoaded(cell, &error));
        if (!error.empty()) {
            std::printf("  binder error: %s\n", error.c_str());
        }
    });
    partition.setOnCellUnloading([&](const WorldCell& cell) { binder.onCellUnloading(cell); });

    StreamingFocus focus;
    focus.position = glm::dvec3(50.0, 0.0, 50.0);
    partition.setFocus(focus);
    partition.flush();

    CHECK(binder.boundCellCount() == 1);
    CHECK(binder.entityCount() == 1);
    CHECK(scene.entityCount() == 2); // cell root + cooked entity
    const Entity root = binder.cellRoot(CellCoord{0, 0});
    CHECK(root.isValid());

    partition.clear();
    CHECK(binder.boundCellCount() == 0);
    CHECK(scene.entityCount() == 0);
}

TEST_CASE("M7-02 origin rebase shifts scene roots, physics bodies and the camera")
{
    JobSystem jobs(1);
    ECSManager ecs;
    Scene scene(ecs);
    Entity root = scene.createEntity("far-root");
    scene.transform(root)->setPosition(glm::dvec3(6000.0, 10.0, -4000.0));
    scene.updateTransforms();

    physics::PhysicsWorldConfig physicsConfig;
    physicsConfig.workerThreads = 1;
    physics::PhysicsWorld physics(physicsConfig);
    physics::BodyDesc body;
    body.shape = physics::ShapeDesc::box(glm::vec3(0.5f));
    body.motion = physics::MotionType::Dynamic;
    body.position = glm::dvec3(6000.0, 20.0, -4000.0);
    body.entity = root;
    const std::uint32_t bodyId = physics.createBody(body);
    REQUIRE(bodyId != 0);
    physics.setBodyLinearVelocity(bodyId, glm::vec3(3.0f, 0.0f, 0.0f));

    Camera camera;
    camera.setPosition(glm::dvec3(6000.0, 20.0, -4000.0));
    camera.setTarget(glm::dvec3(6001.0, 20.0, -4000.0));

    WorldOrigin origin;
    OriginShiftReport report =
        rebaseWorld(scene, physics, origin, glm::dvec3(6000.0, 20.0, -4000.0), &camera);
    REQUIRE(report.rebase.rebased);
    CHECK(origin.offset() == glm::dvec3(6144.0, 0.0, -4096.0));
    CHECK(report.sceneRootsMoved == 1);
    CHECK(report.physicsBodiesMoved == 1);
    CHECK(report.cameraMoved);
    CHECK(scene.transform(root)->position() == glm::dvec3(6000.0 - 6144.0, 10.0, -4000.0 + 4096.0));
    CHECK(camera.position() == glm::dvec3(6000.0 - 6144.0, 20.0, -4000.0 + 4096.0));

    glm::dvec3 bodyPosition{};
    glm::quat bodyRotation{};
    REQUIRE(physics.bodyTransform(bodyId, bodyPosition, bodyRotation));
    CHECK(std::abs(bodyPosition.x - (6000.0 - 6144.0)) < 1e-3);
    CHECK(std::abs(bodyPosition.y - 20.0) < 1e-3);
    CHECK(std::abs(bodyPosition.z - (-4000.0 + 4096.0)) < 1e-3);
    CHECK(physics.bodyLinearVelocity(bodyId) == glm::vec3(3.0f, 0.0f, 0.0f));

    // A second query at the same place must not move anything again.
    const std::size_t before = report.sceneRootsMoved;
    OriginShiftReport again =
        rebaseWorld(scene, physics, origin, glm::dvec3(6000.0, 20.0, -4000.0));
    CHECK(!again.rebase.rebased);
    CHECK(again.sceneRootsMoved == 0);
    CHECK(before == 1);
}

TEST_CASE("M7-02 origin conversion round-trips and rejects non-finite focus")
{
    WorldOrigin origin;
    origin.reset(glm::dvec3(1024.0, 0.0, -2048.0));
    const glm::dvec3 absolute(10000.0, 42.0, -5000.0);
    CHECK(origin.toWorld(origin.toLocal(absolute)) == absolute);
    CHECK(!origin.update(glm::dvec3(std::numeric_limits<double>::quiet_NaN(), 0.0, 0.0)).rebased);
    CHECK(origin.offset() == glm::dvec3(1024.0, 0.0, -2048.0));
}
