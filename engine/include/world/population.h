// engine/include/world/population.h
// M7-09 open-world population: pedestrians and lane-graph traffic with
// simulation LOD and strict spawn/despawn budgets.
//
// Three tiers:
//  - Full: inside `fullRadius`, every agent is simulated (steering, car
//    following, crossings).
//  - Simplified: inside `simplifiedRadius`, agents advance on a coarse timer
//    with cheaper motion. They still exist and are drawn.
//  - Statistical: inside `statisticalRadius`, counts are maintained but agents
//    are not stepped; this is the tier that lets a 4 km world contain thousands
//    of people without thousands of updates.
//
// Agents are spawned to a target count around the focus and retired outside
// the despawn radius, at most `spawnBudget`/`despawnBudget` per frame. Every
// decision uses a deterministic xorshift RNG, so a dedicated server and a test
// replay produce the same population.
#pragma once

#include "world/world_partition.h"

#include <glm/glm.hpp>

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ge::world
{

struct LaneNode {
    glm::dvec3 position{0.0};
    float speedLimitKph = 30.0f;
};

struct Lane {
    std::uint32_t from = 0;
    std::uint32_t to = 0;
    float widthMeters = 3.5f;
    float speedLimitKph = 30.0f;
    bool sidewalk = false;
    bool crosswalk = false;
};

class LaneGraph
{
public:
    std::uint32_t addNode(const glm::dvec3& position, float speedLimitKph = 30.0f);
    std::uint32_t addLane(std::uint32_t from, std::uint32_t to, float widthMeters = 3.5f,
                          float speedLimitKph = 30.0f, bool sidewalk = false,
                          bool crosswalk = false);
    std::uint32_t nodeCount() const noexcept
    {
        return static_cast<std::uint32_t>(m_nodes.size());
    }
    std::uint32_t laneCount() const noexcept
    {
        return static_cast<std::uint32_t>(m_lanes.size());
    }
    const LaneNode& node(std::uint32_t id) const
    {
        return m_nodes.at(id);
    }
    const Lane& lane(std::uint32_t id) const
    {
        return m_lanes.at(id);
    }
    std::vector<LaneNode>& nodes()
    {
        return m_nodes;
    }
    std::vector<Lane>& lanes()
    {
        return m_lanes;
    }
    const std::vector<LaneNode>& nodes() const
    {
        return m_nodes;
    }
    const std::vector<Lane>& lanes() const
    {
        return m_lanes;
    }

    float laneLength(std::uint32_t laneId) const;
    glm::dvec3 samplePosition(std::uint32_t laneId, float distanceAlong) const;
    glm::vec3 sampleDirection(std::uint32_t laneId) const;
    std::uint32_t nextLane(std::uint32_t laneId, std::uint32_t randomValue) const;
    std::uint32_t randomRoadLane(std::uint32_t randomValue) const;
    std::uint32_t randomSidewalkLane(std::uint32_t randomValue) const;
    std::uint64_t stateHash() const;

private:
    std::vector<LaneNode> m_nodes;
    std::vector<Lane> m_lanes;
    std::vector<std::uint32_t> m_roadLanes;
    std::vector<std::uint32_t> m_sidewalkLanes;
};

enum class SimulationTier : std::uint8_t { Full = 0, Simplified = 1, Statistical = 2, Culled = 3 };

const char* simulationTierName(SimulationTier tier) noexcept;

struct Pedestrian {
    std::uint64_t id = 0;
    glm::dvec3 position{0.0};
    glm::vec3 velocity{0.0};
    float heading = 0.0f;
    float speed = 1.35f;
    std::uint32_t lane = 0;
    float laneDistance = 0.0f;
    bool crossing = false;
    bool waiting = false;
    float animationPhase = 0.0f;
    SimulationTier tier = SimulationTier::Full;
    std::uint32_t randomState = 1;
};

struct TrafficAgent {
    std::uint64_t id = 0;
    glm::dvec3 position{0.0};
    glm::vec3 velocity{0.0};
    float heading = 0.0f;
    float speed = 0.0f;
    float targetSpeed = 0.0f;
    std::uint32_t lane = 0;
    float laneDistance = 0.0f;
    float lengthMeters = 4.4f;
    SimulationTier tier = SimulationTier::Full;
    std::uint32_t randomState = 1;
    bool stopped = false;
};

struct PopulationConfig {
    std::uint32_t targetPedestrians = 200;
    std::uint32_t targetVehicles = 100;
    std::uint32_t maxPedestrians = 400;
    std::uint32_t maxVehicles = 200;
    float spawnRadiusMeters = 220.0f;
    float fullRadiusMeters = 90.0f;
    float simplifiedRadiusMeters = 320.0f;
    float statisticalRadiusMeters = 1400.0f;
    float despawnRadiusMeters = 1600.0f;
    std::uint32_t spawnBudgetPerFrame = 4;
    std::uint32_t despawnBudgetPerFrame = 4;
    float simplifiedTickSeconds = 0.25f;
    float pedestrianWalkSpeed = 1.35f;
    float pedestrianRunSpeed = 2.6f;
    float vehicleFollowDistance = 12.0f;
    float vehicleAcceleration = 4.0f;
    float vehicleBraking = 8.0f;
    float cellSizeMeters = 256.0f;
};

struct PopulationStats {
    std::uint32_t pedestrians = 0;
    std::uint32_t vehicles = 0;
    std::uint32_t pedestriansFull = 0;
    std::uint32_t pedestriansSimplified = 0;
    std::uint32_t pedestriansStatistical = 0;
    std::uint32_t vehiclesFull = 0;
    std::uint32_t vehiclesSimplified = 0;
    std::uint32_t vehiclesStatistical = 0;
    std::uint32_t spawnedThisFrame = 0;
    std::uint32_t despawnedThisFrame = 0;
    std::uint32_t budgetSkippedSpawns = 0;
    std::uint32_t budgetSkippedDespawns = 0;
};

class PopulationSystem
{
public:
    explicit PopulationSystem(PopulationConfig config = {});

    void setLaneGraph(std::shared_ptr<LaneGraph> graph);
    const std::shared_ptr<LaneGraph>& laneGraph() const noexcept
    {
        return m_graph;
    }
    const PopulationConfig& config() const noexcept
    {
        return m_config;
    }
    void setConfig(const PopulationConfig& config)
    {
        m_config = config;
    }

    // Seeds the deterministic RNG. Two systems with the same seed and focus
    // sequence spawn the same population.
    void setSeed(std::uint64_t seed);

    // One frame. Spawns up to the target, assigns tiers, steps full and
    // simplified agents, and retires agents beyond the despawn radius.
    void update(const glm::dvec3& focus, float deltaSeconds);

    // Explicit spawns are still subject to the caps but not to the automatic
    // spawn budget; tests and mission scripts use them.
    std::uint64_t spawnPedestrian(const glm::dvec3& position, std::uint32_t lane = 0);
    std::uint64_t spawnVehicle(const glm::dvec3& position, std::uint32_t lane = 0);
    void despawnPedestrian(std::uint64_t id);
    void despawnVehicle(std::uint64_t id);
    void removeCell(const CellCoord& cell);

    const std::vector<Pedestrian>& pedestrians() const noexcept
    {
        return m_pedestrians;
    }
    const std::vector<TrafficAgent>& vehicles() const noexcept
    {
        return m_vehicles;
    }
    std::vector<Pedestrian>& pedestrians() noexcept
    {
        return m_pedestrians;
    }
    std::vector<TrafficAgent>& vehicles() noexcept
    {
        return m_vehicles;
    }

    const PopulationStats& stats() const noexcept
    {
        return m_stats;
    }
    std::uint64_t stateHash() const;

    // Complete state for a world save. Agents keep their ids, lanes, tier and
    // RNG state, so a reload resumes the same population rather than
    // re-spawning a different one.
    struct SavedState {
        std::uint64_t rngState = 0;
        std::uint64_t nextId = 1;
        std::vector<Pedestrian> pedestrians;
        std::vector<TrafficAgent> vehicles;
    };
    SavedState captureState() const;
    void restoreState(const SavedState& state);

private:
    std::uint32_t nextRandom();
    float nextFloat01();
    std::uint32_t randomRange(std::uint32_t range);
    void assignTiers(const glm::dvec3& focus);
    void spawnToTarget(const glm::dvec3& focus);
    void despawnOutside(const glm::dvec3& focus);
    void updatePedestrian(Pedestrian& ped, float dt, bool simplified);
    void updateVehicle(TrafficAgent& car, float dt, bool simplified);
    float vehicleGapAhead(const TrafficAgent& car) const;

    PopulationConfig m_config;
    std::shared_ptr<LaneGraph> m_graph;
    std::vector<Pedestrian> m_pedestrians;
    std::vector<TrafficAgent> m_vehicles;
    PopulationStats m_stats{};
    std::uint64_t m_rngState = 0x9E3779B97F4A7C15ull;
    std::uint64_t m_nextId = 1;
    float m_simplifiedAccumulator = 0.0f;
    std::uint32_t m_budgetSkippedSpawns = 0;
    std::uint32_t m_budgetSkippedDespawns = 0;
};

} // namespace ge::world
