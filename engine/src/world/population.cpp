// engine/src/world/population.cpp
#include "world/population.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace ge::world
{
namespace
{

float distanceSquaredXZ(const glm::dvec3& a, const glm::dvec3& b)
{
    const double dx = a.x - b.x;
    const double dz = a.z - b.z;
    return static_cast<float>(dx * dx + dz * dz);
}

std::uint64_t hashBytes(std::uint64_t h, const void* data, std::size_t bytes)
{
    const auto* p = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < bytes; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

} // namespace

const char* simulationTierName(SimulationTier tier) noexcept
{
    switch (tier) {
    case SimulationTier::Full:
        return "Full";
    case SimulationTier::Simplified:
        return "Simplified";
    case SimulationTier::Statistical:
        return "Statistical";
    case SimulationTier::Culled:
        return "Culled";
    default:
        return "Unknown";
    }
}

// ---------------------------------------------------------------------------
// LaneGraph
// ---------------------------------------------------------------------------
std::uint32_t LaneGraph::addNode(const glm::dvec3& position, float speedLimitKph)
{
    m_nodes.push_back({position, speedLimitKph});
    return static_cast<std::uint32_t>(m_nodes.size() - 1);
}

std::uint32_t LaneGraph::addLane(std::uint32_t from, std::uint32_t to, float widthMeters,
                                 float speedLimitKph, bool sidewalk, bool crosswalk)
{
    if (from >= m_nodes.size() || to >= m_nodes.size() || from == to) {
        return 0xFFFFFFFFu;
    }
    Lane lane;
    lane.from = from;
    lane.to = to;
    lane.widthMeters = std::max(widthMeters, 0.1f);
    lane.speedLimitKph = std::max(speedLimitKph, 1.0f);
    lane.sidewalk = sidewalk;
    lane.crosswalk = crosswalk;
    m_lanes.push_back(lane);
    const std::uint32_t id = static_cast<std::uint32_t>(m_lanes.size() - 1);
    if (sidewalk) {
        m_sidewalkLanes.push_back(id);
    } else {
        m_roadLanes.push_back(id);
    }
    return id;
}

float LaneGraph::laneLength(std::uint32_t laneId) const
{
    if (laneId >= m_lanes.size()) {
        return 0.0f;
    }
    const Lane& l = m_lanes[laneId];
    return static_cast<float>(glm::length(m_nodes[l.to].position - m_nodes[l.from].position));
}

glm::dvec3 LaneGraph::samplePosition(std::uint32_t laneId, float distanceAlong) const
{
    if (laneId >= m_lanes.size()) {
        return glm::dvec3(0.0);
    }
    const Lane& l = m_lanes[laneId];
    const glm::dvec3 a = m_nodes[l.from].position;
    const glm::dvec3 b = m_nodes[l.to].position;
    const float length = std::max(laneLength(laneId), 1.0e-4f);
    const float t = glm::clamp(distanceAlong / length, 0.0f, 1.0f);
    return glm::mix(a, b, static_cast<double>(t));
}

glm::vec3 LaneGraph::sampleDirection(std::uint32_t laneId) const
{
    if (laneId >= m_lanes.size()) {
        return glm::vec3(0.0f, 0.0f, 1.0f);
    }
    const Lane& l = m_lanes[laneId];
    const glm::dvec3 d = m_nodes[l.to].position - m_nodes[l.from].position;
    return glm::length(d) > 1.0e-6 ? glm::normalize(glm::vec3(d)) : glm::vec3(0.0f, 0.0f, 1.0f);
}

std::uint32_t LaneGraph::nextLane(std::uint32_t laneId, std::uint32_t randomValue) const
{
    if (laneId >= m_lanes.size()) {
        return randomValue % std::max<std::uint32_t>(1u, laneCount());
    }
    const std::uint32_t to = m_lanes[laneId].to;
    std::vector<std::uint32_t> outgoing;
    for (std::uint32_t i = 0; i < m_lanes.size(); ++i) {
        if (m_lanes[i].from == to && m_lanes[i].sidewalk == m_lanes[laneId].sidewalk) {
            outgoing.push_back(i);
        }
    }
    if (outgoing.empty()) {
        const auto& pool = m_lanes[laneId].sidewalk ? m_sidewalkLanes : m_roadLanes;
        return pool.empty() ? laneId : pool[randomValue % pool.size()];
    }
    return outgoing[randomValue % outgoing.size()];
}

std::uint32_t LaneGraph::randomRoadLane(std::uint32_t randomValue) const
{
    if (m_roadLanes.empty()) {
        return 0xFFFFFFFFu;
    }
    return m_roadLanes[randomValue % m_roadLanes.size()];
}

std::uint32_t LaneGraph::randomSidewalkLane(std::uint32_t randomValue) const
{
    if (m_sidewalkLanes.empty()) {
        return 0xFFFFFFFFu;
    }
    return m_sidewalkLanes[randomValue % m_sidewalkLanes.size()];
}

std::uint64_t LaneGraph::stateHash() const
{
    std::uint64_t h = 1469598103934665603ull;
    for (const LaneNode& node : m_nodes) {
        h = hashBytes(h, &node.position, sizeof(node.position));
        h = hashBytes(h, &node.speedLimitKph, sizeof(node.speedLimitKph));
    }
    for (const Lane& lane : m_lanes) {
        h = hashBytes(h, &lane, sizeof(lane));
    }
    return h;
}

// ---------------------------------------------------------------------------
// PopulationSystem
// ---------------------------------------------------------------------------
PopulationSystem::PopulationSystem(PopulationConfig config) : m_config(std::move(config)) {}

void PopulationSystem::setLaneGraph(std::shared_ptr<LaneGraph> graph)
{
    m_graph = std::move(graph);
}

void PopulationSystem::setSeed(std::uint64_t seed)
{
    m_rngState = seed == 0 ? 0x9E3779B97F4A7C15ull : seed;
}

std::uint32_t PopulationSystem::nextRandom()
{
    m_rngState ^= m_rngState << 13u;
    m_rngState ^= m_rngState >> 7u;
    m_rngState ^= m_rngState << 17u;
    return static_cast<std::uint32_t>(m_rngState >> 16u);
}

float PopulationSystem::nextFloat01()
{
    return static_cast<float>(nextRandom() & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
}

std::uint32_t PopulationSystem::randomRange(std::uint32_t range)
{
    return range == 0 ? 0 : nextRandom() % range;
}

std::uint64_t PopulationSystem::spawnPedestrian(const glm::dvec3& position, std::uint32_t lane)
{
    if (m_pedestrians.size() >= m_config.maxPedestrians) {
        return 0;
    }
    Pedestrian ped;
    ped.id = m_nextId++;
    ped.position = position;
    ped.randomState = nextRandom();
    ped.speed = m_config.pedestrianWalkSpeed * (0.8f + 0.4f * nextFloat01());
    ped.heading = nextFloat01() * 6.2831853f;
    ped.lane = lane;
    if (m_graph && lane == 0 && m_graph->laneCount() > 0) {
        ped.lane = m_graph->randomSidewalkLane(ped.randomState);
        if (ped.lane == 0xFFFFFFFFu) {
            ped.lane = m_graph->randomRoadLane(ped.randomState);
        }
        if (ped.lane != 0xFFFFFFFFu) {
            ped.position = m_graph->samplePosition(ped.lane, 0.0f);
            ped.crossing = m_graph->lane(ped.lane).crosswalk;
        }
    }
    m_pedestrians.push_back(ped);
    return ped.id;
}

std::uint64_t PopulationSystem::spawnVehicle(const glm::dvec3& position, std::uint32_t lane)
{
    if (m_vehicles.size() >= m_config.maxVehicles) {
        return 0;
    }
    TrafficAgent car;
    car.id = m_nextId++;
    car.position = position;
    car.randomState = nextRandom();
    car.lane = lane;
    if (m_graph && lane == 0 && m_graph->laneCount() > 0) {
        car.lane = m_graph->randomRoadLane(car.randomState);
        if (car.lane != 0xFFFFFFFFu) {
            car.position = m_graph->samplePosition(car.lane, 0.0f);
            car.targetSpeed = m_graph->lane(car.lane).speedLimitKph / 3.6f;
        }
    } else if (m_graph && lane < m_graph->laneCount()) {
        car.targetSpeed = m_graph->lane(lane).speedLimitKph / 3.6f;
    }
    m_vehicles.push_back(car);
    return car.id;
}

void PopulationSystem::despawnPedestrian(std::uint64_t id)
{
    m_pedestrians.erase(std::remove_if(m_pedestrians.begin(), m_pedestrians.end(),
                                       [id](const Pedestrian& ped) { return ped.id == id; }),
                        m_pedestrians.end());
}

void PopulationSystem::despawnVehicle(std::uint64_t id)
{
    m_vehicles.erase(std::remove_if(m_vehicles.begin(), m_vehicles.end(),
                                    [id](const TrafficAgent& car) { return car.id == id; }),
                     m_vehicles.end());
}

void PopulationSystem::removeCell(const CellCoord& cell)
{
    const auto belongs = [&](const glm::dvec3& position) {
        return cellFromWorld(position, static_cast<double>(m_config.cellSizeMeters)) == cell;
    };
    m_pedestrians.erase(
        std::remove_if(m_pedestrians.begin(), m_pedestrians.end(),
                       [&](const Pedestrian& ped) { return belongs(ped.position); }),
        m_pedestrians.end());
    m_vehicles.erase(std::remove_if(m_vehicles.begin(), m_vehicles.end(),
                                    [&](const TrafficAgent& car) { return belongs(car.position); }),
                     m_vehicles.end());
}

void PopulationSystem::assignTiers(const glm::dvec3& focus)
{
    const auto tierFor = [&](const glm::dvec3& position) {
        const float d2 = distanceSquaredXZ(position, focus);
        if (d2 <= m_config.fullRadiusMeters * m_config.fullRadiusMeters) {
            return SimulationTier::Full;
        }
        if (d2 <= m_config.simplifiedRadiusMeters * m_config.simplifiedRadiusMeters) {
            return SimulationTier::Simplified;
        }
        if (d2 <= m_config.statisticalRadiusMeters * m_config.statisticalRadiusMeters) {
            return SimulationTier::Statistical;
        }
        return SimulationTier::Culled;
    };
    for (Pedestrian& ped : m_pedestrians) {
        ped.tier = tierFor(ped.position);
    }
    for (TrafficAgent& car : m_vehicles) {
        car.tier = tierFor(car.position);
    }
}

void PopulationSystem::updatePedestrian(Pedestrian& ped, float dt, bool simplified)
{
    if (ped.waiting) {
        ped.velocity = glm::vec3(0.0f);
        return;
    }
    if (!m_graph || ped.lane >= m_graph->laneCount()) {
        // No lane graph: a bounded deterministic wander, so the test and the
        // procedural capstone still have moving pedestrians.
        const float turn = (static_cast<float>(ped.randomState & 0xFFu) / 255.0f - 0.5f) * 1.5f;
        ped.heading += turn * dt;
        ped.velocity = glm::vec3(std::sin(ped.heading), 0.0f, std::cos(ped.heading)) * ped.speed;
        ped.position += glm::dvec3(ped.velocity) * static_cast<double>(dt);
        ped.animationPhase += dt * ped.speed;
        return;
    }
    const float laneLength = m_graph->laneLength(ped.lane);
    ped.laneDistance += ped.speed * dt * (ped.crossing ? 1.6f : 1.0f);
    if (ped.laneDistance >= laneLength) {
        ped.lane = m_graph->nextLane(ped.lane, ped.randomState);
        ped.laneDistance = 0.0f;
        ped.crossing = m_graph->lane(ped.lane).crosswalk;
        ped.randomState = ped.randomState * 1664525u + 1013904223u;
    }
    const glm::dvec3 next = m_graph->samplePosition(ped.lane, ped.laneDistance);
    if (!simplified) {
        const glm::dvec3 delta = next - ped.position;
        if (glm::length(delta) > 1.0e-6) {
            ped.heading = std::atan2(static_cast<float>(delta.x), static_cast<float>(delta.z));
        }
    }
    ped.position = next;
    ped.velocity = m_graph->sampleDirection(ped.lane) * ped.speed;
    ped.animationPhase += dt * ped.speed;
}

float PopulationSystem::vehicleGapAhead(const TrafficAgent& car) const
{
    if (!m_graph) {
        return std::numeric_limits<float>::max();
    }
    float gap = std::numeric_limits<float>::max();
    for (const TrafficAgent& other : m_vehicles) {
        if (other.id == car.id || other.lane != car.lane ||
            other.laneDistance <= car.laneDistance) {
            continue;
        }
        gap = std::min(gap, other.laneDistance - car.laneDistance - car.lengthMeters);
    }
    return gap;
}

void PopulationSystem::updateVehicle(TrafficAgent& car, float dt, bool simplified)
{
    const float desired = m_graph && car.lane < m_graph->laneCount()
                              ? m_graph->lane(car.lane).speedLimitKph / 3.6f
                              : std::max(car.targetSpeed, 8.0f);
    float target = desired;
    if (!simplified) {
        const float gap = vehicleGapAhead(car);
        if (gap < m_config.vehicleFollowDistance) {
            target = std::max(0.0f, (gap - 2.0f) * 0.8f);
        }
    }
    car.targetSpeed = target;
    if (car.speed < target) {
        car.speed = std::min(target, car.speed + m_config.vehicleAcceleration * dt);
    } else {
        car.speed = std::max(target, car.speed - m_config.vehicleBraking * dt);
    }
    car.stopped = car.speed < 0.15f;
    if (!m_graph || car.lane >= m_graph->laneCount()) {
        const glm::vec3 direction(std::sin(car.heading), 0.0f, std::cos(car.heading));
        car.position += glm::dvec3(direction) * static_cast<double>(car.speed * dt);
        car.velocity = direction * car.speed;
        return;
    }
    const float laneLength = m_graph->laneLength(car.lane);
    car.laneDistance += car.speed * dt;
    if (car.laneDistance >= laneLength) {
        car.lane = m_graph->nextLane(car.lane, car.randomState);
        car.laneDistance = 0.0f;
        car.randomState = car.randomState * 1664525u + 1013904223u;
    }
    car.position = m_graph->samplePosition(car.lane, car.laneDistance);
    const glm::vec3 direction = m_graph->sampleDirection(car.lane);
    car.velocity = direction * car.speed;
    car.heading = std::atan2(direction.x, direction.z);
}

void PopulationSystem::spawnToTarget(const glm::dvec3& focus)
{
    std::uint32_t spawnBudget = m_config.spawnBudgetPerFrame;
    const auto spawnAtFocus = [&](bool vehicle) {
        if (spawnBudget == 0) {
            return false;
        }
        const float radius =
            std::max(10.0f, std::min(m_config.spawnRadiusMeters, m_config.statisticalRadiusMeters));
        const float angle = nextFloat01() * 6.2831853f;
        const float distance = std::sqrt(nextFloat01()) * radius;
        const glm::dvec3 position =
            focus + glm::dvec3(std::cos(angle) * distance, 0.0, std::sin(angle) * distance);
        if (vehicle) {
            if (spawnVehicle(position) == 0) {
                return false;
            }
        } else if (spawnPedestrian(position) == 0) {
            return false;
        }
        --spawnBudget;
        ++m_stats.spawnedThisFrame;
        return true;
    };

    while (m_pedestrians.size() < m_config.targetPedestrians) {
        if (!spawnAtFocus(false)) {
            ++m_budgetSkippedSpawns;
            break;
        }
    }
    while (m_vehicles.size() < m_config.targetVehicles) {
        if (!spawnAtFocus(true)) {
            ++m_budgetSkippedSpawns;
            break;
        }
    }
}

void PopulationSystem::despawnOutside(const glm::dvec3& focus)
{
    std::uint32_t budget = m_config.despawnBudgetPerFrame;
    const float despawnSq = m_config.despawnRadiusMeters * m_config.despawnRadiusMeters;
    const auto outside = [&](const glm::dvec3& position) {
        return distanceSquaredXZ(position, focus) > despawnSq;
    };
    while (budget > 0) {
        auto pedIt = std::find_if(m_pedestrians.begin(), m_pedestrians.end(),
                                  [&](const Pedestrian& ped) { return outside(ped.position); });
        if (pedIt != m_pedestrians.end()) {
            m_pedestrians.erase(pedIt);
            --budget;
            ++m_stats.despawnedThisFrame;
            continue;
        }
        auto carIt = std::find_if(m_vehicles.begin(), m_vehicles.end(),
                                  [&](const TrafficAgent& car) { return outside(car.position); });
        if (carIt != m_vehicles.end()) {
            m_vehicles.erase(carIt);
            --budget;
            ++m_stats.despawnedThisFrame;
            continue;
        }
        break;
    }
    if (budget == 0) {
        ++m_budgetSkippedDespawns;
    }
}

void PopulationSystem::update(const glm::dvec3& focus, float deltaSeconds)
{
    if (!std::isfinite(deltaSeconds) || deltaSeconds <= 0.0f) {
        deltaSeconds = 1.0f / 60.0f;
    }
    deltaSeconds = std::min(deltaSeconds, 0.25f);

    m_stats = {};
    m_budgetSkippedSpawns = 0;
    m_budgetSkippedDespawns = 0;
    assignTiers(focus);
    spawnToTarget(focus);

    m_simplifiedAccumulator += deltaSeconds;
    const bool simplifiedTick = m_simplifiedAccumulator >= m_config.simplifiedTickSeconds;
    const float simplifiedDt = simplifiedTick ? m_simplifiedAccumulator : 0.0f;
    if (simplifiedTick) {
        m_simplifiedAccumulator = 0.0f;
    }

    for (Pedestrian& ped : m_pedestrians) {
        if (ped.tier == SimulationTier::Full) {
            updatePedestrian(ped, deltaSeconds, false);
        } else if (ped.tier == SimulationTier::Simplified && simplifiedTick) {
            updatePedestrian(ped, simplifiedDt, true);
        }
    }
    for (TrafficAgent& car : m_vehicles) {
        if (car.tier == SimulationTier::Full) {
            updateVehicle(car, deltaSeconds, false);
        } else if (car.tier == SimulationTier::Simplified && simplifiedTick) {
            updateVehicle(car, simplifiedDt, true);
        }
    }

    despawnOutside(focus);
    // Re-assign after movement/despawn so the stats match this frame.
    assignTiers(focus);
    m_stats.pedestrians = static_cast<std::uint32_t>(m_pedestrians.size());
    m_stats.vehicles = static_cast<std::uint32_t>(m_vehicles.size());
    for (const Pedestrian& ped : m_pedestrians) {
        switch (ped.tier) {
        case SimulationTier::Full:
            ++m_stats.pedestriansFull;
            break;
        case SimulationTier::Simplified:
            ++m_stats.pedestriansSimplified;
            break;
        case SimulationTier::Statistical:
            ++m_stats.pedestriansStatistical;
            break;
        default:
            break;
        }
    }
    for (const TrafficAgent& car : m_vehicles) {
        switch (car.tier) {
        case SimulationTier::Full:
            ++m_stats.vehiclesFull;
            break;
        case SimulationTier::Simplified:
            ++m_stats.vehiclesSimplified;
            break;
        case SimulationTier::Statistical:
            ++m_stats.vehiclesStatistical;
            break;
        default:
            break;
        }
    }
    m_stats.budgetSkippedSpawns = m_budgetSkippedSpawns;
    m_stats.budgetSkippedDespawns = m_budgetSkippedDespawns;
}

PopulationSystem::SavedState PopulationSystem::captureState() const
{
    SavedState state;
    state.rngState = m_rngState;
    state.nextId = m_nextId;
    state.pedestrians = m_pedestrians;
    state.vehicles = m_vehicles;
    return state;
}

void PopulationSystem::restoreState(const SavedState& state)
{
    m_rngState = state.rngState == 0 ? 0x9E3779B97F4A7C15ull : state.rngState;
    m_nextId = std::max<std::uint64_t>(state.nextId, 1);
    m_pedestrians = state.pedestrians;
    m_vehicles = state.vehicles;
    m_simplifiedAccumulator = 0.0f;
}

std::uint64_t PopulationSystem::stateHash() const
{
    std::uint64_t h = 1469598103934665603ull;
    h = hashBytes(h, &m_rngState, sizeof(m_rngState));
    for (const Pedestrian& ped : m_pedestrians) {
        h = hashBytes(h, &ped.id, sizeof(ped.id));
        h = hashBytes(h, &ped.position, sizeof(ped.position));
        h = hashBytes(h, &ped.heading, sizeof(ped.heading));
        h = hashBytes(h, &ped.lane, sizeof(ped.lane));
        h = hashBytes(h, &ped.laneDistance, sizeof(ped.laneDistance));
        h = hashBytes(h, &ped.tier, sizeof(ped.tier));
    }
    for (const TrafficAgent& car : m_vehicles) {
        h = hashBytes(h, &car.id, sizeof(car.id));
        h = hashBytes(h, &car.position, sizeof(car.position));
        h = hashBytes(h, &car.speed, sizeof(car.speed));
        h = hashBytes(h, &car.lane, sizeof(car.lane));
        h = hashBytes(h, &car.laneDistance, sizeof(car.laneDistance));
        h = hashBytes(h, &car.tier, sizeof(car.tier));
    }
    return h;
}

} // namespace ge::world
