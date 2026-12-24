// tests/m7_navigation_tests.cpp
// M7-08 Recast/Detour tiled navigation and behaviour trees.
#include "ai/behaviour_tree.h"
#include "ai/navmesh.h"
#include "testing_framework.h"

#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

using namespace ge;
using namespace ge::ai;

namespace
{

assets::CookedNavSource flatPlane(float size, float cell)
{
    assets::CookedNavSource source;
    const int cells = static_cast<int>(size / cell);
    for (int z = 0; z <= cells; ++z) {
        for (int x = 0; x <= cells; ++x) {
            source.vertices.emplace_back(static_cast<float>(x) * cell, 0.0f,
                                         static_cast<float>(z) * cell);
        }
    }
    const auto at = [&](int x, int z) { return static_cast<std::uint32_t>(z * (cells + 1) + x); };
    for (int z = 0; z < cells; ++z) {
        for (int x = 0; x < cells; ++x) {
            source.indices.push_back(at(x, z));
            source.indices.push_back(at(x, z + 1));
            source.indices.push_back(at(x + 1, z));
            source.indices.push_back(at(x + 1, z));
            source.indices.push_back(at(x, z + 1));
            source.indices.push_back(at(x + 1, z + 1));
            source.triangleAreas.push_back(1);
            source.triangleAreas.push_back(1);
        }
    }
    return source;
}

NodePtr makeAction(int* count)
{
    return std::make_shared<ActionNode>([count](Blackboard&, float) {
        ++*count;
        return NodeStatus::Success;
    });
}

} // namespace

TEST_CASE("M7-08 Recast bakes a Detour tile that answers paths")
{
    const assets::CookedNavSource source = flatPlane(64.0f, 0.5f);
    NavMeshConfig config;
    config.cellSize = 0.3f;
    config.cellHeight = 0.2f;
    config.tileSizeCells = 32;
    config.agentRadius = 0.35f;
    config.agentHeight = 1.8f;

    NavMeshTileData tile;
    std::string error;
    REQUIRE(NavMeshBuilder::bakeTile(source, config, world::CellCoord{0, 0}, tile, &error));
    CHECK(tile.valid());
    CHECK(tile.polyCount > 0);
    CHECK(!tile.bytes.empty());
    CHECK(tile.boundsMax.x > tile.boundsMin.x);
    CHECK(tile.boundsMax.z > tile.boundsMin.z);

    NavMesh nav(config);
    REQUIRE(nav.isInitialized());
    REQUIRE(nav.addTile(tile, &error));
    CHECK(nav.hasTile(world::CellCoord{0, 0}));
    CHECK(nav.tileCount() == 1);

    std::vector<glm::dvec3> path;
    REQUIRE(nav.findPath(glm::dvec3(2.0, 0.0, 2.0), glm::dvec3(7.0, 0.0, 6.0), path, &error));
    CHECK(path.size() >= 2);
    CHECK(glm::length(path.front() - glm::dvec3(2.0, 0.0, 2.0)) < 1.0);
    CHECK(glm::length(path.back() - glm::dvec3(7.0, 0.0, 6.0)) < 1.0);

    glm::dvec3 closest{0.0};
    CHECK(nav.closestPoint(glm::dvec3(3.0, 0.0, 3.0), closest));
    CHECK(glm::length(closest - glm::dvec3(3.0, 0.0, 3.0)) < 1.0);
    CHECK(nav.cellForPoint(glm::dvec3(3.0, 0.0, 3.0)) == (world::CellCoord{0, 0}));

    const std::uint64_t hash = nav.stateHash();
    NavMeshTileData second;
    REQUIRE(NavMeshBuilder::bakeTile(source, config, world::CellCoord{1, 0}, second, &error));
    REQUIRE(nav.addTile(second, &error));
    CHECK(nav.stateHash() != hash);
    CHECK(nav.removeTile(world::CellCoord{0, 0}));
    CHECK(!nav.hasTile(world::CellCoord{0, 0}));
    CHECK(nav.tileCount() == 1);
}

TEST_CASE("M7-08 navmesh survives an origin-like translation and reports off-mesh points")
{
    const assets::CookedNavSource source = flatPlane(32.0f, 0.5f);
    NavMeshConfig config;
    config.cellSize = 0.3f;
    NavMeshTileData tile;
    std::string error;
    REQUIRE(NavMeshBuilder::bakeTile(source, config, world::CellCoord{0, 0}, tile, &error));
    NavMesh nav(config);
    REQUIRE(nav.addTile(tile, &error));

    std::vector<glm::dvec3> path;
    CHECK(!nav.findPath(glm::dvec3(2.0, 0.0, 2.0), glm::dvec3(100.0, 0.0, 100.0), path, &error));
    // The endpoint is off the tile; Detour may project it onto the nearest
    // polygon if it is within the query extents, but a point far outside must
    // fail rather than invent a path.
    CHECK((!path.empty() || !error.empty()));

    NavMesh empty(config);
    std::vector<glm::dvec3> none;
    CHECK(!empty.findPath(glm::dvec3(0.0), glm::dvec3(1.0), none, &error));
}

TEST_CASE("M7-08 behaviour tree sequence, selector and blackboard")
{
    int actions = 0;
    auto condition = std::make_shared<ConditionNode>([](Blackboard& bb) {
        // blackboardGet returns null for a missing key.
        const bool* ready = blackboardGet<bool>(bb, "ready");
        return ready != nullptr && *ready;
    });
    auto setReady = std::make_shared<ActionNode>([](Blackboard& bb, float) {
        bb["ready"] = true;
        return NodeStatus::Success;
    });
    auto sequence = std::make_shared<SequenceNode>(
        std::vector<NodePtr>{condition, setReady, makeAction(&actions)});
    BehaviourTree tree(sequence);
    tree.blackboard()["ready"] = false;

    CHECK(tree.tick(1.0f / 60.0f) == NodeStatus::Failure);
    CHECK(actions == 0);
    tree.reset();
    tree.blackboard()["ready"] = true;
    CHECK(tree.tick(1.0f / 60.0f) == NodeStatus::Success);
    CHECK(actions == 1);

    auto failing =
        std::make_shared<ActionNode>([](Blackboard&, float) { return NodeStatus::Failure; });
    auto fallback =
        std::make_shared<SelectorNode>(std::vector<NodePtr>{failing, makeAction(&actions)});
    tree.setRoot(fallback);
    tree.reset();
    CHECK(tree.tick(1.0f / 60.0f) == NodeStatus::Success);
    CHECK(actions == 2);

    auto inverted = std::make_shared<InverterNode>(failing);
    tree.setRoot(inverted);
    CHECK(tree.tick(1.0f / 60.0f) == NodeStatus::Success);
}

TEST_CASE("M7-08 behaviour tree running, repeat, wait, cooldown and parallel")
{
    Blackboard board;
    auto wait = std::make_shared<WaitNode>(0.1f);
    CHECK(wait->tick(board, 0.04f) == NodeStatus::Running);
    CHECK(wait->tick(board, 0.04f) == NodeStatus::Running);
    CHECK(wait->tick(board, 0.04f) == NodeStatus::Success);
    wait->reset();
    CHECK(wait->tick(board, 0.2f) == NodeStatus::Success);

    int repeats = 0;
    auto repeat = std::make_shared<RepeatNode>(makeAction(&repeats), 3);
    CHECK(repeat->tick(board, 1.0f / 60.0f) == NodeStatus::Running);
    CHECK(repeat->tick(board, 1.0f / 60.0f) == NodeStatus::Running);
    CHECK(repeat->tick(board, 1.0f / 60.0f) == NodeStatus::Success);
    CHECK(repeats == 3);

    int cooldownActions = 0;
    auto cooldown = std::make_shared<CooldownNode>(makeAction(&cooldownActions), 0.5f);
    CHECK(cooldown->tick(board, 0.0f) == NodeStatus::Success);
    CHECK(cooldownActions == 1);
    CHECK(cooldown->tick(board, 0.1f) == NodeStatus::Failure);
    CHECK(cooldown->tick(board, 0.5f) == NodeStatus::Success);
    CHECK(cooldownActions == 2);

    auto success =
        std::make_shared<ActionNode>([](Blackboard&, float) { return NodeStatus::Success; });
    auto failure =
        std::make_shared<ActionNode>([](Blackboard&, float) { return NodeStatus::Failure; });
    auto parallel = std::make_shared<ParallelNode>(std::vector<NodePtr>{success, failure}, 1, 2);
    CHECK(parallel->tick(board, 1.0f / 60.0f) == NodeStatus::Success);
    auto parallelFail =
        std::make_shared<ParallelNode>(std::vector<NodePtr>{success, failure}, 2, 1);
    CHECK(parallelFail->tick(board, 1.0f / 60.0f) == NodeStatus::Failure);
}

TEST_CASE("M7-08 streamed adjacent tiles connect for a cross-cell path")
{
    const assets::CookedNavSource source = flatPlane(64.0f, 0.5f);
    NavMeshConfig config;
    config.cellSize = 0.3f;
    config.cellHeight = 0.2f;
    config.tileSizeCells = 32;
    config.agentRadius = 0.35f;
    NavMesh nav(config);
    std::string error;
    for (int x = 0; x < 2; ++x) {
        NavMeshTileData tile;
        REQUIRE(NavMeshBuilder::bakeTile(source, config, world::CellCoord{x, 0}, tile, &error));
        REQUIRE(nav.addTile(tile, &error));
    }
    std::vector<glm::dvec3> path;
    const bool ok =
        nav.findPath(glm::dvec3(2.0, 0.0, 2.0), glm::dvec3(18.0, 0.0, 2.0), path, &error);
    CHECK(ok);
    CHECK(path.size() >= 2);
}

TEST_CASE("M7-08 navmesh tiles follow world-cell load and unload events")
{
    const assets::CookedNavSource source = flatPlane(64.0f, 0.5f);
    NavMeshConfig config;
    config.cellSize = 0.3f;
    config.tileSizeCells = 32;
    NavMesh nav(config);
    NavMeshCellStreamer streamer(nav, config, source);
    world::WorldCell cell;
    cell.coord = world::CellCoord{0, 0};
    std::string error;
    REQUIRE(streamer.onCellLoaded(cell, &error));
    CHECK(nav.hasTile(world::CellCoord{0, 0}));
    CHECK(streamer.bakedTileCount() == 1);
    std::vector<glm::dvec3> path;
    CHECK(nav.findPath(glm::dvec3(2.0, 0.0, 2.0), glm::dvec3(7.0, 0.0, 6.0), path, &error));
    streamer.onCellUnloading(cell);
    CHECK(!nav.hasTile(world::CellCoord{0, 0}));
    CHECK(nav.tileCount() == 0);
}

TEST_CASE("M8-06 malformed Detour tiles cannot read out of bounds or evict a valid tile")
{
    NavMeshConfig config;
    NavMeshTileData tile;
    std::string error;
    REQUIRE(NavMeshBuilder::bakeTile(flatPlane(16.0f, 0.5f), config, {0, 0}, tile, &error));
    NavMesh nav(config);
    REQUIRE(nav.addTile(tile));
    const auto hash = nav.stateHash();
    // Every truncated prefix must be rejected before Detour receives it.
    for (std::size_t length = 0; length < tile.bytes.size(); ++length) {
        NavMeshTileData bad = tile;
        bad.bytes.resize(length);
        REQUIRE(!nav.addTile(bad));
        REQUIRE(nav.stateHash() == hash);
    }
    NavMeshTileData bad = tile;
    bad.bytes.insert(bad.bytes.end(), 16, 0);
    CHECK(!nav.addTile(bad));
    bad = tile;
    bad.coord.x = 4;
    CHECK(!nav.addTile(bad));
    bad = tile;
    std::fill(bad.bytes.begin(), bad.bytes.end(), 0xff);
    CHECK(!nav.addTile(bad));
    CHECK(nav.stateHash() == hash);
}
