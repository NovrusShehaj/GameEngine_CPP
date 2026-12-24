// tests/m7_review_tests.cpp
// Regressions found in review of the M7 branch that run without a GPU: cell
// roots under a caller's parent, origin rebase of deep hierarchies, the soak
// memory fit after the frame ring wraps, admission at the resident cap, and a
// saved vehicle's driver after a load.
#include "assets/cooked_formats.h"
#include "core/Scene.h"
#include "core/job_system.h"
#include "gameplay/open_world_save.h"
#include "physics/physics_world.h"
#include "physics/vehicle.h"
#include "scene/components.h"
#include "scene/cooked_scene.h"
#include "scene/reflection.h"
#include "testing_framework.h"
#include "world/origin.h"
#include "world/streaming_telemetry.h"
#include "world/world_partition.h"

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <memory>
#include <string>
#include <vector>

using namespace ge;
using namespace ge::world;

namespace
{

std::vector<std::uint8_t> cellBytes(const std::string& name)
{
    scene::ComponentRegistry& registry = scene::defaultComponentRegistry();
    ECSManager ecs;
    Scene source(ecs);
    const Entity root = source.createEntity(name);
    source.ecs().addComponent<Name>(root, Name{name + "-entity"});
    source.ecs().addComponent<SceneEntityId>(root, SceneEntityId{{1}});
    source.updateTransforms();
    assets::CookedLevelData level;
    level.guid = assets::AssetGuid::fromPathDeterministic("levels/" + name + ".level");
    level.name = name;
    std::string error;
    REQUIRE(scene::flattenSceneToCookedTable(source, registry, level.entities, &error));
    return level.serialize();
}

WorldPartitionConfig gridConfig()
{
    WorldPartitionConfig config;
    config.cellSize = 100.0;
    config.loadRadius = 149.0; // the 3x3 cells around the focus
    config.maxInFlightLoads = 8;
    config.maxLoadsIssuedPerFrame = 16;
    config.maxCompletionsPerFrame = 16;
    config.maxUnloadsPerFrame = 16;
    config.mainThreadBudgetMs = 100.0;
    return config;
}

bool loaded(const WorldPartition& partition, CellCoord coord)
{
    const WorldCell* cell = partition.findCell(coord);
    return cell != nullptr && cell->state == CellState::Loaded;
}

bool near(const glm::dvec3& a, const glm::dvec3& b, double tolerance = 1e-6)
{
    return glm::length(a - b) < tolerance;
}

} // namespace

TEST_CASE("unloading one streamed cell leaves the caller's parent and the other cells")
{
    JobSystem jobs(2);
    auto source = std::make_shared<InMemoryWorldCellSource>();
    source->setCell(CellCoord{0, 0}, cellBytes("a"));
    source->setCell(CellCoord{3, 0}, cellBytes("b"));
    WorldPartitionConfig config = gridConfig();
    config.loadRadius = 40.0; // only the cell the focus is in
    config.unloadRadius = 45.0;
    WorldPartition partition(jobs, config);
    partition.setSource(source);

    ECSManager ecs;
    Scene scene(ecs);
    const Entity world = scene.createEntity("world");
    const Entity mine = scene.createEntity("caller-owned");
    REQUIRE(scene.setParent(mine, world));
    WorldCellSceneBinder binder(scene, scene::defaultComponentRegistry(), world);
    partition.setOnCellLoaded([&](const WorldCell& cell) { CHECK(binder.onCellLoaded(cell)); });
    partition.setOnCellUnloading([&](const WorldCell& cell) { binder.onCellUnloading(cell); });

    // Load cell (0,0), then walk to (3,0) so (0,0) unloads and (3,0) loads.
    StreamingFocus focus;
    focus.position = glm::dvec3(50.0, 0.0, 50.0);
    partition.setFocus(focus);
    partition.flush();
    REQUIRE(binder.boundCellCount() == 1);
    const Entity firstRoot = binder.cellRoot(CellCoord{0, 0});
    REQUIRE(firstRoot.isValid());
    CHECK(firstRoot != world); // each cell has its own root under the parent
    CHECK(scene.ancestors(firstRoot).size() == 1);

    focus.position = glm::dvec3(350.0, 0.0, 50.0);
    partition.setFocus(focus);
    partition.flush();
    REQUIRE(loaded(partition, CellCoord{3, 0}));
    REQUIRE(!loaded(partition, CellCoord{0, 0}));
    CHECK(scene.isAlive(world));
    CHECK(scene.isAlive(mine));
    CHECK(!scene.isAlive(firstRoot));
    const Entity secondRoot = binder.cellRoot(CellCoord{3, 0});
    CHECK(secondRoot.isValid() && scene.isAlive(secondRoot));
}

TEST_CASE("an origin rebase leaves every level of a hierarchy in place in one update")
{
    ECSManager ecs;
    Scene scene(ecs);
    const Entity root = scene.createEntity("root");
    const Entity mid = scene.createEntity("mid");
    const Entity leaf = scene.createEntity("leaf");
    REQUIRE(scene.setParent(mid, root));
    REQUIRE(scene.setParent(leaf, mid));
    scene.transform(root)->setPosition(glm::dvec3(6000.0, 10.0, -4000.0));
    scene.transform(root)->setRotation(glm::angleAxis(0.7f, glm::vec3(0.0f, 1.0f, 0.0f)));
    scene.transform(mid)->setPosition(glm::dvec3(3.0, 0.0, 1.0));
    scene.transform(mid)->setRotation(glm::angleAxis(0.4f, glm::vec3(1.0f, 0.0f, 0.0f)));
    scene.transform(leaf)->setPosition(glm::dvec3(0.0, 2.0, 5.0));
    scene.updateTransforms();
    const glm::dvec3 leafBefore = scene.worldPosition(leaf);
    const glm::dvec3 midBefore = scene.worldPosition(mid);

    physics::PhysicsWorld physics;
    WorldOrigin origin;
    const OriginShiftReport report = rebaseWorld(scene, physics, origin, leafBefore);
    REQUIRE(report.rebase.rebased);
    const glm::dvec3 delta = report.rebase.delta;
    // The cached values, read without the on-demand path: every level moved
    // by exactly the rebase delta after rebaseWorld's single update.
    CHECK(near(scene.transform(mid)->worldPosition(), midBefore - delta, 1e-6));
    CHECK(near(scene.transform(leaf)->worldPosition(), leafBefore - delta, 1e-6));
    // The on-demand composition agrees with the cache (ancestors are applied
    // nearest parent first, so a rotated chain composes correctly).
    scene.transform(leaf)->setPosition(glm::dvec3(0.0, 2.0, 5.0)); // marks it stale
    const glm::mat4 composed = scene.worldMatrix(leaf);
    scene.updateTransforms();
    const glm::mat4 cached = scene.transform(leaf)->worldMatrix();
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            CHECK(std::abs(composed[c][r] - cached[c][r]) < 1e-3f);
        }
    }
}

TEST_CASE("the soak memory fit uses chronological order after the frame ring wraps")
{
    TelemetryBudget budget;
    budget.maxStoredFrames = 100;
    budget.maxMemorySlopeBytesPerFrame = 1024.0;
    StreamingTelemetry telemetry(budget);
    // 150 frames leaking 10 kB each: the ring keeps the last 100.
    for (std::uint64_t i = 0; i < 150; ++i) {
        FrameTelemetry frame;
        frame.frameIndex = i;
        frame.frameTimeMs = 10.0;
        frame.residentRamBytes = 100'000'000ull + i * 10'000ull;
        telemetry.record(frame);
    }
    const std::vector<FrameTelemetry> frames = telemetry.frames();
    REQUIRE(frames.size() == 100u);
    CHECK(frames.front().frameIndex == 50u);
    CHECK(frames.back().frameIndex == 149u);
    const TelemetrySummary summary = telemetry.summarize();
    // Fitted out of order, the leak came out as about -6.4 kB per frame and
    // passed the flat-memory check.
    CHECK(std::abs(summary.memorySlopeBytesPerFrame - 10'000.0) < 1.0);
    bool flagged = false;
    for (const std::string& failure : summary.failures) {
        flagged = flagged || failure == "memory did not stay flat";
    }
    CHECK(flagged);
}

TEST_CASE("at the resident cap, closer cells displace farther ones")
{
    JobSystem jobs(2);
    auto source = std::make_shared<InMemoryWorldCellSource>();
    const std::vector<std::uint8_t> bytes = cellBytes("grid");
    for (int z = -2; z <= 2; ++z) {
        for (int x = -2; x <= 8; ++x) {
            source->setCell({x, z}, bytes);
        }
    }
    WorldPartitionConfig config = gridConfig();
    config.maxResidentCells = 4;
    config.unloadRadius = 2000.0; // nothing unloads by distance
    WorldPartition partition(jobs, config);
    partition.setSource(source);

    StreamingFocus focus;
    focus.position = glm::dvec3(50.0, 0.0, 50.0);
    partition.setFocus(focus);
    partition.flush();
    REQUIRE(loaded(partition, CellCoord{0, 0}));

    // Move six cells over. The old cells are still inside unloadRadius, so
    // only admission at the cap can make room for the new ones.
    focus.position = glm::dvec3(650.0, 0.0, 50.0);
    partition.setFocus(focus);
    partition.flush();
    CHECK(loaded(partition, CellCoord{6, 0}));
    CHECK(!loaded(partition, CellCoord{0, 0}));
    CHECK(partition.residentCellCount() <= 4u);
}

TEST_CASE("a saved vehicle keeps its driver after the save is loaded")
{
    scene::ComponentRegistry& registry = scene::defaultComponentRegistry();
    ECSManager ecs;
    Scene scene(ecs);
    scene.createEntity("prop");
    const Entity player = scene.createEntity("player");
    scene.updateTransforms();

    physics::PhysicsWorldConfig physicsConfig;
    physicsConfig.workerThreads = 1;
    physics::PhysicsWorld physics(physicsConfig);
    physics::Vehicle vehicle(physics);
    REQUIRE(vehicle.spawn(glm::dvec3(1.0, 1.0, 2.0), 0.0f));
    REQUIRE(vehicle.enter(player));

    gameplay::OpenWorldCaptureInput capture;
    capture.scene = &scene;
    capture.registry = &registry;
    capture.vehicles = {&vehicle};
    const gameplay::OpenWorldSave save = captureOpenWorld(capture);

    gameplay::OpenWorldRestoreInput restore;
    restore.scene = &scene;
    restore.registry = &registry;
    restore.vehicles = {&vehicle};
    std::string error;
    REQUIRE(restoreOpenWorld(save, restore, &error));

    // The load recreated every entity, so the driver is the new "player".
    Entity restoredPlayer;
    for (std::size_t slot = 0; slot < ecs.capacity(); ++slot) {
        const Entity e = ecs.findEntity(static_cast<EntityIndex>(slot));
        const Name* name = e.isValid() ? ecs.tryGetComponent<Name>(e) : nullptr;
        if (name != nullptr && name->value == "player") {
            restoredPlayer = e;
        }
    }
    REQUIRE(restoredPlayer.isValid());
    CHECK(vehicle.occupied());
    CHECK(vehicle.driver() == restoredPlayer);
}
