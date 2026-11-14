// tests/m7_population_tests.cpp
// M7-09 pedestrians, lane-graph traffic, simulation LOD and spawn budgets.
#include "testing_framework.h"
#include "world/population.h"

#include <cmath>
#include <memory>
#include <vector>

using namespace ge::world;

namespace
{

std::shared_ptr<LaneGraph> straightRoad(float length = 200.0f)
{
    auto graph = std::make_shared<LaneGraph>();
    const auto a = graph->addNode(glm::dvec3(0.0, 0.0, 0.0), 50.0f);
    const auto b = graph->addNode(glm::dvec3(0.0, 0.0, length * 0.5f), 50.0f);
    const auto c = graph->addNode(glm::dvec3(0.0, 0.0, length), 50.0f);
    graph->addLane(a, b, 3.5f, 50.0f, false);
    graph->addLane(b, c, 3.5f, 50.0f, false);
    const auto sa = graph->addNode(glm::dvec3(4.0, 0.0, 0.0), 6.0f);
    const auto sb = graph->addNode(glm::dvec3(4.0, 0.0, length), 6.0f);
    graph->addLane(sa, sb, 2.0f, 6.0f, true);
    return graph;
}

} // namespace

TEST_CASE("M7-09 lane graph samples lanes and connects them")
{
    const auto graph = straightRoad(100.0f);
    REQUIRE(graph->nodeCount() == 5);
    REQUIRE(graph->laneCount() == 3);
    CHECK(std::abs(graph->laneLength(0) - 50.0f) < 0.01f);
    const glm::dvec3 midpoint = graph->samplePosition(0, 25.0f);
    CHECK(std::abs(midpoint.z - 25.0) < 0.01);
    const glm::vec3 direction = graph->sampleDirection(0);
    CHECK(direction.z > 0.99f);
    CHECK(graph->nextLane(0, 0) == 1);
    CHECK(graph->randomRoadLane(0) < graph->laneCount());
    CHECK(graph->randomSidewalkLane(0) == 2);
    CHECK(graph->stateHash() != 0);
}

TEST_CASE("M7-09 population spawns to target within the per-frame budget")
{
    PopulationConfig config;
    config.targetPedestrians = 40;
    config.targetVehicles = 20;
    config.maxPedestrians = 200;
    config.maxVehicles = 100;
    config.spawnBudgetPerFrame = 3;
    config.spawnRadiusMeters = 200.0f;
    config.fullRadiusMeters = 80.0f;
    config.simplifiedRadiusMeters = 300.0f;
    config.statisticalRadiusMeters = 800.0f;
    config.despawnRadiusMeters = 1500.0f;
    PopulationSystem population(config);
    population.setSeed(1234);

    population.update(glm::dvec3(0.0), 1.0f / 60.0f);
    CHECK(population.stats().spawnedThisFrame <= config.spawnBudgetPerFrame);
    for (int i = 0; i < 120; ++i) {
        population.update(glm::dvec3(0.0), 1.0f / 60.0f);
    }
    CHECK(population.stats().pedestrians == config.targetPedestrians);
    CHECK(population.stats().vehicles == config.targetVehicles);
    CHECK(population.stats().pedestriansFull + population.stats().pedestriansSimplified +
              population.stats().pedestriansStatistical ==
          config.targetPedestrians);
    CHECK(population.stats().vehiclesFull + population.stats().vehiclesSimplified +
              population.stats().vehiclesStatistical ==
          config.targetVehicles);
    CHECK(population.stats().vehiclesFull > 0);
    CHECK(population.stats().vehiclesSimplified > 0);
}

TEST_CASE("M7-09 simulation tiers keep far agents statistical and despawn slowly")
{
    PopulationConfig config;
    config.targetPedestrians = 0;
    config.targetVehicles = 0;
    config.spawnBudgetPerFrame = 0;
    config.despawnBudgetPerFrame = 1;
    config.fullRadiusMeters = 50.0f;
    config.simplifiedRadiusMeters = 200.0f;
    config.statisticalRadiusMeters = 900.0f;
    config.despawnRadiusMeters = 5000.0f;
    PopulationSystem population(config);
    const auto nearId = population.spawnPedestrian(glm::dvec3(10.0, 0.0, 0.0));
    const auto midId = population.spawnPedestrian(glm::dvec3(100.0, 0.0, 0.0));
    const auto farId = population.spawnPedestrian(glm::dvec3(500.0, 0.0, 0.0));
    const auto goneId = population.spawnPedestrian(glm::dvec3(2000.0, 0.0, 0.0));
    REQUIRE(nearId != 0);
    REQUIRE(midId != 0);
    REQUIRE(farId != 0);
    REQUIRE(goneId != 0);

    population.update(glm::dvec3(0.0), 1.0f / 60.0f);
    REQUIRE(population.pedestrians().size() == 4);
    CHECK(population.pedestrians()[0].tier == SimulationTier::Full);
    CHECK(population.pedestrians()[1].tier == SimulationTier::Simplified);
    CHECK(population.pedestrians()[2].tier == SimulationTier::Statistical);
    CHECK(population.pedestrians()[3].tier == SimulationTier::Culled);
    const glm::dvec3 farBefore = population.pedestrians()[2].position;
    config.despawnRadiusMeters = 1000.0f;
    population.setConfig(config);
    population.update(glm::dvec3(0.0), 1.0f / 60.0f);
    CHECK(population.pedestrians().size() == 3); // only one despawn this frame
    CHECK(population.stats().despawnedThisFrame == 1);
    for (const Pedestrian& ped : population.pedestrians()) {
        if (ped.id == farId) {
            CHECK(ped.position == farBefore); // statistical agents do not move
        }
    }
}

TEST_CASE("M7-09 traffic follows the lane graph and keeps a gap")
{
    PopulationConfig config;
    config.targetPedestrians = 0;
    config.targetVehicles = 0;
    config.spawnBudgetPerFrame = 0;
    config.despawnBudgetPerFrame = 0;
    config.fullRadiusMeters = 1000.0f;
    config.simplifiedRadiusMeters = 1000.0f;
    config.statisticalRadiusMeters = 2000.0f;
    PopulationSystem population(config);
    population.setLaneGraph(straightRoad(200.0f));
    const auto leadId = population.spawnVehicle(glm::dvec3(0.0, 0.0, 10.0), 1);
    const auto followId = population.spawnVehicle(glm::dvec3(0.0, 0.0, 0.0), 1);
    REQUIRE(leadId != 0);
    REQUIRE(followId != 0);
    REQUIRE(population.vehicles().size() == 2);
    population.vehicles()[0].laneDistance = 25.0f;
    population.vehicles()[0].speed = 8.0f;
    population.vehicles()[0].lane = 1;
    population.vehicles()[1].laneDistance = 10.0f;
    population.vehicles()[1].speed = 8.0f;
    population.vehicles()[1].lane = 1;
    for (int i = 0; i < 120; ++i) {
        population.update(glm::dvec3(0.0), 1.0f / 60.0f);
    }
    REQUIRE(population.vehicles().size() == 2);
    float leadDistance = -1.0f;
    float followDistance = -1.0f;
    for (const TrafficAgent& car : population.vehicles()) {
        if (car.id == leadId) {
            leadDistance = car.laneDistance;
        }
        if (car.id == followId) {
            followDistance = car.laneDistance;
        }
    }
    CHECK(leadDistance > 0.0f);
    CHECK(followDistance >= 0.0f);
    if (leadDistance >= followDistance) {
        CHECK(leadDistance - followDistance > 2.0f);
    }
    CHECK(population.stats().vehiclesFull == 2);
}

TEST_CASE("M7-09 population is deterministic and cell removal is immediate")
{
    PopulationConfig config;
    config.targetPedestrians = 20;
    config.targetVehicles = 10;
    config.spawnBudgetPerFrame = 10;
    config.spawnRadiusMeters = 10.0f;
    config.despawnRadiusMeters = 800.0f;
    PopulationSystem a(config);
    PopulationSystem b(config);
    a.setSeed(0xABCDEF);
    b.setSeed(0xABCDEF);
    for (int i = 0; i < 10; ++i) {
        a.update(glm::dvec3(32.0, 0.0, 32.0), 1.0f / 60.0f);
        b.update(glm::dvec3(32.0, 0.0, 32.0), 1.0f / 60.0f);
    }
    CHECK(a.stateHash() == b.stateHash());
    CHECK(a.stats().pedestrians == b.stats().pedestrians);
    CHECK(a.stats().vehicles == b.stats().vehicles);

    a.removeCell(cellFromWorld(glm::dvec3(32.0), 256.0));
    b.removeCell(cellFromWorld(glm::dvec3(32.0), 256.0));
    CHECK(a.stateHash() == b.stateHash());
    CHECK(a.pedestrians().empty());
    CHECK(a.vehicles().empty());

    PopulationSystem different(config);
    different.setSeed(0xABCDEF + 1);
    for (int i = 0; i < 10; ++i) {
        different.update(glm::dvec3(32.0, 0.0, 32.0), 1.0f / 60.0f);
    }
    CHECK(different.stateHash() != b.stateHash());
}
