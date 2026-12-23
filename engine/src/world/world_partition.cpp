// engine/src/world/world_partition.cpp
#include "world/world_partition.h"

#include "assets/cooked_formats.h"
#include "core/Scene.h"
#include "core/log.h"
#include "scene/cooked_scene.h"
#include "scene/reflection.h"
#include "scene/scene_serializer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <limits>
#include <set>
#include <utility>

namespace ge::world
{
namespace
{

double steadyNowSeconds()
{
    using Clock = std::chrono::steady_clock;
    static const Clock::time_point start = Clock::now();
    return std::chrono::duration<double>(Clock::now() - start).count();
}

double distanceSquared(const glm::dvec3& a, const glm::dvec3& b)
{
    const glm::dvec3 d = a - b;
    return glm::dot(d, d);
}

bool inCircle(const CellCoord& c, double cellSize, const glm::dvec3& center, double radius)
{
    // Closest point on the cell square to the query point, so a cell whose
    // edge is inside the radius is loaded rather than only its centre.
    const glm::dvec3 cellMin(static_cast<double>(c.x) * cellSize, 0.0,
                             static_cast<double>(c.z) * cellSize);
    const glm::dvec3 cellMax = cellMin + glm::dvec3(cellSize, 0.0, cellSize);
    const glm::dvec3 closest(glm::clamp(center.x, cellMin.x, cellMax.x), center.y,
                             glm::clamp(center.z, cellMin.z, cellMax.z));
    return distanceSquared(closest, glm::dvec3(center.x, center.y, center.z)) <= radius * radius;
}

} // namespace

std::string cellFileName(const CellCoord& coord)
{
    return "cell_" + std::to_string(coord.x) + "_" + std::to_string(coord.z) + ".gelevel";
}

CellCoord cellFromWorld(const glm::dvec3& position, double cellSize) noexcept
{
    if (!(cellSize > 0.0)) {
        return {};
    }
    return {static_cast<std::int32_t>(std::floor(position.x / cellSize)),
            static_cast<std::int32_t>(std::floor(position.z / cellSize))};
}

glm::dvec3 cellCenter(const CellCoord& coord, double cellSize) noexcept
{
    return {static_cast<double>(coord.x) * cellSize + cellSize * 0.5, 0.0,
            static_cast<double>(coord.z) * cellSize + cellSize * 0.5};
}

const char* cellStateName(CellState state) noexcept
{
    switch (state) {
    case CellState::Unloaded:
        return "Unloaded";
    case CellState::Queued:
        return "Queued";
    case CellState::Loading:
        return "Loading";
    case CellState::Loaded:
        return "Loaded";
    case CellState::Unloading:
        return "Unloading";
    case CellState::Failed:
        return "Failed";
    default:
        return "Unknown";
    }
}

// ---------------------------------------------------------------------------
// Sources
// ---------------------------------------------------------------------------
void InMemoryWorldCellSource::setCell(const CellCoord& coord,
                                      std::vector<std::uint8_t> cookedLevelBytes)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cells[coord] = std::move(cookedLevelBytes);
}

void InMemoryWorldCellSource::removeCell(const CellCoord& coord)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cells.erase(coord);
}

std::size_t InMemoryWorldCellSource::cellCount() const
{
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_cells.size();
}

CellLoadResult InMemoryWorldCellSource::load(const CellCoord& coord)
{
    CellLoadResult result;
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto it = m_cells.find(coord);
    if (it == m_cells.end()) {
        result.error =
            "cell " + std::to_string(coord.x) + "," + std::to_string(coord.z) + " is not present";
        return result;
    }
    result.ok = true;
    result.bytes = it->second;
    return result;
}

void InMemoryWorldCellSource::unload(const CellCoord&)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    ++m_unloadCount;
}

DirectoryWorldCellSource::DirectoryWorldCellSource(std::filesystem::path root,
                                                   std::size_t maxCellBytes)
    : m_root(std::move(root)), m_maxCellBytes(maxCellBytes)
{
}

CellLoadResult DirectoryWorldCellSource::load(const CellCoord& coord)
{
    CellLoadResult result;
    const std::filesystem::path path = m_root / cellFileName(coord);
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec) {
        result.error = "cannot stat " + path.string() + ": " + ec.message();
        return result;
    }
    if (size == 0 || size > m_maxCellBytes) {
        result.error = "cell " + path.string() + " has invalid size " + std::to_string(size);
        return result;
    }

    std::ifstream in(path, std::ios::binary);
    if (!in) {
        result.error = "cannot open " + path.string();
        return result;
    }
    result.bytes.resize(static_cast<std::size_t>(size));
    in.read(reinterpret_cast<char*>(result.bytes.data()),
            static_cast<std::streamsize>(result.bytes.size()));
    if (!in) {
        result.error = "short read from " + path.string();
        result.bytes.clear();
        return result;
    }

    // Validate the cooked envelope and the level schema here, on the worker
    // thread, so a corrupt cell never reaches scene instantiation.
    assets::CookedLevelData level;
    std::string error;
    if (!assets::CookedLevelData::deserialize(result.bytes, level, &error)) {
        result.error = path.string() + ": " + error;
        result.bytes.clear();
        return result;
    }
    for (const assets::AssetGuid& dep : level.dependencies) {
        if (dep.hi != 0) {
            result.dependencyIds.push_back(dep.hi);
        }
    }
    result.ok = true;
    return result;
}

// ---------------------------------------------------------------------------
// WorldPartition
// ---------------------------------------------------------------------------
WorldPartition::WorldPartition(JobSystem& jobs, WorldPartitionConfig config)
    : m_jobs(jobs), m_config(std::move(config))
{
    if (!(m_config.cellSize > 1.0)) {
        m_config.cellSize = 256.0;
    }
    if (m_config.unloadRadius <= m_config.loadRadius) {
        m_config.unloadRadius = m_config.loadRadius * 1.25;
    }
    m_config.maxResidentCells = std::max<std::size_t>(m_config.maxResidentCells, 1);
    m_config.maxInFlightLoads = std::max<std::size_t>(m_config.maxInFlightLoads, 1);
    m_config.maxLoadsIssuedPerFrame = std::max<std::size_t>(m_config.maxLoadsIssuedPerFrame, 1);
    m_config.maxCompletionsPerFrame = std::max<std::size_t>(m_config.maxCompletionsPerFrame, 1);
    m_config.maxUnloadsPerFrame = std::max<std::size_t>(m_config.maxUnloadsPerFrame, 1);
}

WorldPartition::~WorldPartition()
{
    // Worker jobs capture `this`, so they must finish before the object dies.
    // The shared source is captured as a shared_ptr by each lambda.
    m_jobs.waitIdle();
}

void WorldPartition::setSource(std::shared_ptr<IWorldCellSource> source)
{
    if (m_inFlight != 0) {
        m_jobs.waitIdle();
    }
    m_source = std::move(source);
}

void WorldPartition::setFocus(const StreamingFocus& focus)
{
    m_focus = focus;
    m_hasFocus = true;
    const CellCoord coord = cellFromWorld(focus.position, m_config.cellSize);
    if (!m_hasFocusCell || !(coord == m_lastFocusCell)) {
        m_lastFocusCell = coord;
        m_hasFocusCell = true;
        m_lastDesiredRefresh = -1.0e30;
    }
}

std::size_t WorldPartition::residentCellCount() const
{
    std::size_t count = 0;
    for (const auto& [coord, cell] : m_cells) {
        (void)coord;
        if (cell.state == CellState::Loaded || cell.state == CellState::Loading ||
            cell.state == CellState::Queued) {
            ++count;
        }
    }
    return count;
}

bool WorldPartition::isSettled() const
{
    if (m_inFlight != 0) {
        return false;
    }
    for (const auto& [coord, cell] : m_cells) {
        (void)coord;
        if (cell.state == CellState::Queued || cell.state == CellState::Loading ||
            cell.state == CellState::Unloading) {
            return false;
        }
    }
    for (const CellCoord& coord : m_desired) {
        const auto it = m_cells.find(coord);
        if (it == m_cells.end() || it->second.state == CellState::Failed) {
            continue;
        }
        if (it->second.state != CellState::Loaded) {
            return false;
        }
    }
    return true;
}

const WorldCell* WorldPartition::findCell(const CellCoord& coord) const
{
    const auto it = m_cells.find(coord);
    return it != m_cells.end() ? &it->second : nullptr;
}

void WorldPartition::requestCell(const CellCoord& coord)
{
    if (std::find(m_explicit.begin(), m_explicit.end(), coord) == m_explicit.end()) {
        m_explicit.push_back(coord);
    }
    const auto it = m_cells.find(coord);
    if (it != m_cells.end()) {
        it->second.retryRequested = true;
    }
    m_lastDesiredRefresh = -1.0e30;
}

void WorldPartition::cancelRequest(const CellCoord& coord)
{
    m_explicit.erase(std::remove(m_explicit.begin(), m_explicit.end(), coord), m_explicit.end());
    m_lastDesiredRefresh = -1.0e30;
}

std::vector<CellCoord> WorldPartition::desiredCells() const
{
    return m_desired;
}

void WorldPartition::refreshDesired()
{
    m_desired.clear();
    if (!m_hasFocus) {
        return;
    }

    const int radiusCells =
        static_cast<int>(
            std::ceil(std::max(m_config.loadRadius, m_config.unloadRadius) / m_config.cellSize)) +
        1;
    const CellCoord current = cellFromWorld(m_focus.position, m_config.cellSize);
    const glm::dvec3 predicted =
        m_focus.position + m_focus.velocity * m_config.velocityLookAheadSeconds;
    const CellCoord predictedCell = cellFromWorld(predicted, m_config.cellSize);

    struct Candidate {
        CellCoord coord;
        float priority;
    };
    std::vector<Candidate> candidates;
    const std::int32_t minX = std::min(current.x, predictedCell.x) - radiusCells;
    const std::int32_t maxX = std::max(current.x, predictedCell.x) + radiusCells;
    const std::int32_t minZ = std::min(current.z, predictedCell.z) - radiusCells;
    const std::int32_t maxZ = std::max(current.z, predictedCell.z) + radiusCells;
    const std::size_t spanX = static_cast<std::size_t>(maxX - minX + 1);
    const std::size_t spanZ = static_cast<std::size_t>(maxZ - minZ + 1);
    const std::size_t candidateCap =
        std::min<std::size_t>(spanX * spanZ, static_cast<std::size_t>(1u << 20u));
    candidates.reserve(candidateCap);

    for (std::int32_t z = minZ; z <= maxZ; ++z) {
        for (std::int32_t x = minX; x <= maxX; ++x) {
            const CellCoord c{x, z};
            const bool loadCurrent =
                inCircle(c, m_config.cellSize, m_focus.position, m_config.loadRadius);
            const bool loadPredicted =
                inCircle(c, m_config.cellSize, predicted, m_config.loadRadius * 0.85);
            if (!loadCurrent && !loadPredicted) {
                continue;
            }
            const glm::dvec3 center = cellCenter(c, m_config.cellSize);
            const double dCurrent = std::sqrt(distanceSquared(center, m_focus.position));
            const double dPredicted = std::sqrt(distanceSquared(center, predicted));
            float priority = static_cast<float>(dCurrent + 0.35 * dPredicted);
            // A cell along the velocity vector is more likely to be needed than
            // one behind the player at the same distance.
            const glm::dvec3 toCell = center - m_focus.position;
            const double speed = glm::length(m_focus.velocity);
            if (speed > 0.1) {
                const glm::dvec3 dir = m_focus.velocity / speed;
                const double along = glm::dot(glm::normalize(toCell + glm::dvec3(1e-9)), dir);
                priority -= static_cast<float>(std::max(0.0, along) * 64.0);
            }
            candidates.push_back({c, priority});
        }
    }

    for (const CellCoord& c : m_explicit) {
        candidates.push_back({c, -100000.0f});
    }

    std::sort(candidates.begin(), candidates.end(),
              [](const Candidate& a, const Candidate& b) { return a.priority < b.priority; });
    std::set<CellCoord> seen;
    for (const Candidate& candidate : candidates) {
        if (seen.insert(candidate.coord).second) {
            m_desired.push_back(candidate.coord);
        }
    }

    // Mark cells queued for load that are no longer desired and are not in
    // flight as unloaded immediately. This keeps `m_cells` from accumulating
    // entries for cells the player merely passed near briefly.
    for (auto& [coord, cell] : m_cells) {
        if (cell.state == CellState::Queued && seen.find(coord) == seen.end()) {
            cell.state = CellState::Unloaded;
        }
    }
    m_lastDesiredRefresh = steadyNowSeconds();
}

std::size_t WorldPartition::activeCellCount() const
{
    std::size_t active = 0;
    for (const auto& [coord, cell] : m_cells) {
        (void)coord;
        active += cell.state != CellState::Unloaded ? 1u : 0u;
    }
    return active;
}

bool WorldPartition::evictForAdmission(std::size_t incomingRank,
                                       const std::map<CellCoord, std::size_t>& desiredRank,
                                       double now, std::size_t& evicted)
{
    if (evicted >= m_config.maxUnloadsPerFrame) {
        return false;
    }
    // The victim is the lowest-priority resident: one no longer desired (the
    // farthest of those), else the desired one ranked last. Only cells that
    // rank below the incoming one qualify, so the set settles instead of
    // trading places. Cells still loading or unloading are left alone.
    constexpr std::size_t kNotDesired = std::numeric_limits<std::size_t>::max();
    auto victim = m_cells.end();
    std::size_t victimRank = 0;
    double victimDistance = -1.0;
    for (auto it = m_cells.begin(); it != m_cells.end(); ++it) {
        const WorldCell& cell = it->second;
        if (cell.state != CellState::Loaded && cell.state != CellState::Failed) {
            continue;
        }
        const auto rankIt = desiredRank.find(it->first);
        const std::size_t rank = rankIt != desiredRank.end() ? rankIt->second : kNotDesired;
        if (rank <= incomingRank) {
            continue;
        }
        const double distance =
            distanceSquared(cellCenter(it->first, m_config.cellSize), m_focus.position);
        if (rank > victimRank || (rank == victimRank && distance > victimDistance)) {
            victim = it;
            victimRank = rank;
            victimDistance = distance;
        }
    }
    if (victim == m_cells.end()) {
        return false;
    }
    WorldCell& cell = victim->second;
    cell.state = CellState::Unloading;
    cell.stateSinceSeconds = now;
    if (m_onCellUnloading) {
        m_onCellUnloading(cell);
    }
    releaseCell(cell);
    m_cells.erase(victim);
    ++m_stats.cellsUnloaded;
    ++evicted;
    return true;
}

void WorldPartition::queueLoads(double now, double, std::size_t& issued)
{
    if (!m_source || !m_hasFocus) {
        return;
    }

    // Once the resident cap is reached, a desired cell is admitted by evicting
    // a lower-priority resident. Skipping it instead left closer cells
    // unloaded for as long as the older cells stayed inside unloadRadius:
    // unloadExcess() only evicts for capacity once the cap is exceeded, which
    // this admission check prevented.
    std::map<CellCoord, std::size_t> desiredRank;
    for (std::size_t i = 0; i < m_desired.size(); ++i) {
        desiredRank.emplace(m_desired[i], i);
    }
    std::size_t evicted = 0;
    for (std::size_t rank = 0; rank < m_desired.size(); ++rank) {
        const CellCoord& coord = m_desired[rank];
        if (m_inFlight >= m_config.maxInFlightLoads) {
            break;
        }
        auto it = m_cells.find(coord);
        const bool needsSlot = it == m_cells.end() || it->second.state == CellState::Unloaded;
        if (needsSlot && activeCellCount() >= m_config.maxResidentCells &&
            !evictForAdmission(rank, desiredRank, now, evicted)) {
            continue;
        }
        if (it == m_cells.end()) {
            WorldCell cell;
            cell.coord = coord;
            cell.state = CellState::Queued;
            cell.stateSinceSeconds = now;
            it = m_cells.emplace(coord, std::move(cell)).first;
        }
        WorldCell& cell = it->second;
        if (cell.state == CellState::Loaded || cell.state == CellState::Loading ||
            cell.state == CellState::Unloading) {
            continue;
        }
        if (cell.state == CellState::Failed) {
            // A failed cell is not retried in a tight loop. An explicit
            // request, or a positive failedRetrySeconds interval, is required.
            const bool due = m_config.failedRetrySeconds > 0.0 &&
                             now - cell.stateSinceSeconds >= m_config.failedRetrySeconds;
            if (!cell.retryRequested && !due) {
                continue;
            }
            cell.retryRequested = false;
        }
        if (issued >= m_config.maxLoadsIssuedPerFrame) {
            ++m_skippedLoads;
            break;
        }

        cell.state = CellState::Loading;
        cell.stateSinceSeconds = now;
        cell.lastRequestedSeconds = now;
        cell.generation = m_nextGeneration++;
        cell.error.clear();
        ++m_inFlight;
        ++issued;

        const CellCoord loadCoord = coord;
        const std::uint64_t generation = cell.generation;
        std::shared_ptr<IWorldCellSource> source = m_source;
        m_jobs.enqueue([this, source, loadCoord, generation]() {
            CellLoadResult result = source->load(loadCoord);
            CompletedLoad completed;
            completed.coord = loadCoord;
            completed.generation = generation;
            completed.result = std::move(result);
            std::lock_guard<std::mutex> lock(m_completedMutex);
            m_completed.push_back(std::move(completed));
        });
    }
}

bool WorldPartition::budgetExhausted(double deadlineSeconds) const
{
    if (m_config.mainThreadBudgetMs <= 0.0) {
        return false;
    }
    return steadyNowSeconds() >= deadlineSeconds;
}

void WorldPartition::processCompleted(double deadlineSeconds)
{
    std::vector<CompletedLoad> completed;
    {
        std::lock_guard<std::mutex> lock(m_completedMutex);
        completed.swap(m_completed);
    }
    if (completed.empty()) {
        return;
    }

    std::size_t processed = 0;
    std::size_t index = 0;
    for (; index < completed.size(); ++index) {
        if (processed >= m_config.maxCompletionsPerFrame) {
            break;
        }
        if (processed > 0 && budgetExhausted(deadlineSeconds)) {
            break;
        }
        CompletedLoad& load = completed[index];
        --m_inFlight;
        ++processed;

        const auto it = m_cells.find(load.coord);
        if (it == m_cells.end()) {
            // The cell was cleared while the job was in flight.
            continue;
        }
        WorldCell& cell = it->second;
        if (cell.state != CellState::Loading || cell.generation != load.generation) {
            // Superseded by a newer request or unloaded.
            continue;
        }
        if (!load.result.ok) {
            cell.state = CellState::Failed;
            cell.error = std::move(load.result.error);
            cell.stateSinceSeconds = steadyNowSeconds();
            ++m_stats.loadFailures;
            emitFailed(cell);
            continue;
        }
        cell.bytes = std::move(load.result.bytes);
        cell.byteSize = cell.bytes.size();
        cell.state = CellState::Loaded;
        cell.stateSinceSeconds = steadyNowSeconds();
        ++m_stats.cellsLoaded;
        emitLoaded(cell);
    }

    if (index < completed.size()) {
        // Put the remainder back, preserving order. They are processed next
        // frame under the same budget.
        m_deferredCompletions += completed.size() - index;
        std::lock_guard<std::mutex> lock(m_completedMutex);
        std::vector<CompletedLoad> remainder;
        remainder.reserve((completed.size() - index) + m_completed.size());
        for (std::size_t i = index; i < completed.size(); ++i) {
            remainder.push_back(std::move(completed[i]));
        }
        for (CompletedLoad& pending : m_completed) {
            remainder.push_back(std::move(pending));
        }
        m_completed = std::move(remainder);
    }
}

void WorldPartition::emitLoaded(WorldCell& cell)
{
    if (m_onCellLoaded) {
        m_onCellLoaded(cell);
    }
}

void WorldPartition::emitFailed(WorldCell& cell)
{
    if (m_onCellFailed) {
        m_onCellFailed(cell);
    }
}

void WorldPartition::unloadExcess(double now, double deadlineSeconds)
{
    struct Eviction {
        CellCoord coord;
        double distanceSq;
    };
    std::vector<Eviction> evictions;
    const glm::dvec3 predicted =
        m_focus.position + m_focus.velocity * m_config.velocityLookAheadSeconds;
    for (auto& [coord, cell] : m_cells) {
        if (cell.state == CellState::Loaded || cell.state == CellState::Failed) {
            const bool outsideCurrent =
                !m_hasFocus ||
                !inCircle(coord, m_config.cellSize, m_focus.position, m_config.unloadRadius);
            const bool outsidePredicted =
                !m_hasFocus ||
                !inCircle(coord, m_config.cellSize, predicted, m_config.unloadRadius);
            // A cell loaded ahead of the player stays resident until the
            // player either reaches it or turns away from it.
            const bool outside = outsideCurrent && outsidePredicted;
            if (outside) {
                evictions.push_back({coord, distanceSquared(cellCenter(coord, m_config.cellSize),
                                                            m_focus.position)});
            }
        } else if (cell.state == CellState::Queued) {
            const auto desiredIt = std::find(m_desired.begin(), m_desired.end(), coord);
            if (desiredIt == m_desired.end()) {
                cell.state = CellState::Unloaded;
            }
        }
    }

    // If the resident cap is exceeded even inside the unload radius, evict the
    // farthest cells from the focus first.
    std::size_t resident = residentCellCount();
    if (resident > m_config.maxResidentCells) {
        std::vector<Eviction> candidates;
        for (const auto& [coord, cell] : m_cells) {
            if (cell.state == CellState::Loaded) {
                candidates.push_back({coord, distanceSquared(cellCenter(coord, m_config.cellSize),
                                                             m_focus.position)});
            }
        }
        std::sort(candidates.begin(), candidates.end(),
                  [](const Eviction& a, const Eviction& b) { return a.distanceSq > b.distanceSq; });
        for (const Eviction& candidate : candidates) {
            if (resident <= m_config.maxResidentCells) {
                break;
            }
            evictions.push_back(candidate);
            --resident;
        }
    }

    std::sort(evictions.begin(), evictions.end(),
              [](const Eviction& a, const Eviction& b) { return a.distanceSq > b.distanceSq; });

    std::size_t unloaded = 0;
    for (const Eviction& eviction : evictions) {
        if (unloaded >= m_config.maxUnloadsPerFrame) {
            ++m_skippedUnloads;
            break;
        }
        if (unloaded > 0 && budgetExhausted(deadlineSeconds)) {
            ++m_skippedUnloads;
            break;
        }
        auto it = m_cells.find(eviction.coord);
        if (it == m_cells.end()) {
            continue;
        }
        WorldCell& cell = it->second;
        if (cell.state != CellState::Loaded && cell.state != CellState::Failed) {
            continue;
        }
        cell.state = CellState::Unloading;
        cell.stateSinceSeconds = now;
        if (m_onCellUnloading) {
            m_onCellUnloading(cell);
        }
        releaseCell(cell);
        m_cells.erase(it);
        ++m_stats.cellsUnloaded;
        ++unloaded;
    }
}

void WorldPartition::releaseCell(WorldCell& cell)
{
    if (m_source) {
        m_source->unload(cell.coord);
    }
    cell.bytes.clear();
    cell.byteSize = 0;
    cell.state = CellState::Unloaded;
}

void WorldPartition::update(double deltaSeconds)
{
    (void)deltaSeconds;
    const double start = steadyNowSeconds();
    const double deadline = start + std::max(0.0, m_config.mainThreadBudgetMs) / 1000.0;

    processCompleted(deadline);

    if (!m_hasFocus) {
        unloadExcess(start, deadline);
        updateStats((steadyNowSeconds() - start) * 1000.0);
        return;
    }

    const double now = steadyNowSeconds();
    const CellCoord focusCell = cellFromWorld(m_focus.position, m_config.cellSize);
    const bool focusMoved = !m_hasFocusCell || !(focusCell == m_lastFocusCell);
    m_hasFocusCell = true;
    m_lastFocusCell = focusCell;
    if (focusMoved || now - m_lastDesiredRefresh >= m_config.desiredRefreshSeconds) {
        refreshDesired();
    }

    std::size_t issued = 0;
    queueLoads(now, deadline, issued);
    unloadExcess(now, deadline);

    // Anything still desired but not loaded/in flight at the end of the frame
    // was either skipped by the load budget or is waiting for a retry. Count
    // the budget-caused part for telemetry.
    if (m_desired.size() > issued) {
        std::size_t remaining = 0;
        for (const CellCoord& coord : m_desired) {
            const auto it = m_cells.find(coord);
            if (it == m_cells.end() || it->second.state == CellState::Queued ||
                it->second.state == CellState::Failed) {
                ++remaining;
            }
        }
        if (remaining > 0 && m_inFlight >= m_config.maxInFlightLoads) {
            m_skippedLoads += remaining;
        }
    }

    m_lastUpdateSeconds = now;
    updateStats((steadyNowSeconds() - start) * 1000.0);
}

void WorldPartition::flush()
{
    const std::size_t maxIterations = 100000;
    for (std::size_t i = 0; i < maxIterations; ++i) {
        update(0.0);
        if (isSettled()) {
            break;
        }
        // Let worker threads make progress without a timer: waitIdle completes
        // any queued job, then the next update drains completions. The normal
        // path never does this, but a loading screen may.
        if (m_inFlight != 0) {
            m_jobs.waitIdle();
        }
    }
    // Drain one last batch of completions after waitIdle.
    for (std::size_t i = 0; i < maxIterations && m_inFlight == 0 && !isSettled(); ++i) {
        update(0.0);
        if (isSettled()) {
            break;
        }
    }
}

void WorldPartition::clear()
{
    m_hasFocus = false;
    m_desired.clear();
    m_explicit.clear();
    for (auto& [coord, cell] : m_cells) {
        (void)coord;
        if (cell.state == CellState::Loaded || cell.state == CellState::Failed) {
            if (m_onCellUnloading) {
                m_onCellUnloading(cell);
            }
            releaseCell(cell);
            ++m_stats.cellsUnloaded;
        }
    }
    m_cells.clear();
    if (m_inFlight != 0) {
        m_jobs.waitIdle();
    }
    {
        std::lock_guard<std::mutex> lock(m_completedMutex);
        m_completed.clear();
    }
    m_inFlight = 0;
    m_stats.residentCells = 0;
    m_stats.queuedLoads = 0;
    m_stats.inFlightLoads = 0;
    m_stats.residentBytes = 0;
    m_stats.failedCells = 0;
}

void WorldPartition::updateStats(double elapsedMs)
{
    WorldPartitionStats s = m_stats;
    s.residentCells = 0;
    s.queuedLoads = 0;
    s.inFlightLoads = m_inFlight;
    s.failedCells = 0;
    s.residentBytes = 0;
    for (const auto& [coord, cell] : m_cells) {
        (void)coord;
        if (cell.state == CellState::Loaded || cell.state == CellState::Loading) {
            ++s.residentCells;
        }
        if (cell.state == CellState::Queued) {
            ++s.queuedLoads;
        }
        if (cell.state == CellState::Failed) {
            ++s.failedCells;
        }
        if (cell.state == CellState::Loaded) {
            s.residentBytes += cell.byteSize;
        }
    }
    s.cellsLoaded = m_stats.cellsLoaded;
    s.cellsUnloaded = m_stats.cellsUnloaded;
    s.loadFailures = m_stats.loadFailures;
    s.deferredCompletions = m_deferredCompletions;
    s.budgetSkippedLoads = m_skippedLoads;
    s.budgetSkippedUnloads = m_skippedUnloads;
    s.lastMainThreadMs = elapsedMs;
    s.maxMainThreadMs = std::max(m_stats.maxMainThreadMs, elapsedMs);
    m_stats = s;
}

WorldPartitionStats WorldPartition::stats() const
{
    return m_stats;
}

// ---------------------------------------------------------------------------
// Scene binder
// ---------------------------------------------------------------------------
std::uint64_t cellInstanceKey(const CellCoord& coord) noexcept
{
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(coord.x)) << 32u) |
           static_cast<std::uint64_t>(static_cast<std::uint32_t>(coord.z));
}

WorldCellSceneBinder::WorldCellSceneBinder(Scene& scene, const scene::ComponentRegistry& registry,
                                           Entity parent)
    : m_scene(scene), m_registry(registry), m_parent(parent)
{
}

WorldCellSceneBinder::~WorldCellSceneBinder()
{
    for (const auto& [coord, root] : m_roots) {
        (void)coord;
        if (m_scene.isAlive(root)) {
            scene::destroyEntityTree(m_scene, root);
        }
    }
}

bool WorldCellSceneBinder::onCellLoaded(const WorldCell& cell, std::string* outError)
{
    assets::CookedLevelData level;
    if (!assets::CookedLevelData::deserialize(cell.bytes, level, outError)) {
        return false;
    }

    // Every cell gets its own root, attached under the caller's parent when
    // one is given. Using the parent itself as the root made unloading any one
    // cell destroy the parent, every other cell under it and anything else the
    // caller had attached there.
    const Entity root = m_scene.createEntity("stream-cell-" + std::to_string(cell.coord.x) + "-" +
                                             std::to_string(cell.coord.z));
    if (m_parent.isValid() && m_scene.isAlive(m_parent)) {
        m_scene.setParent(root, m_parent);
    }

    scene::CookedInstantiateOptions options;
    options.parent = root;
    options.pathPrefix = {cellInstanceKey(cell.coord)};
    const scene::CookedInstantiateResult result =
        scene::instantiateCookedEntities(level.entities, m_scene, m_registry, options);
    if (!result.ok) {
        scene::destroyEntityTree(m_scene, root);
        if (outError != nullptr) {
            *outError = result.error;
        }
        return false;
    }
    m_roots[cell.coord] = root;
    m_spawnedEntities += result.entities.size();
    return true;
}

void WorldCellSceneBinder::onCellUnloading(const WorldCell& cell)
{
    const auto it = m_roots.find(cell.coord);
    if (it == m_roots.end()) {
        return;
    }
    if (m_scene.isAlive(it->second)) {
        scene::destroyEntityTree(m_scene, it->second);
    }
    m_roots.erase(it);
}

Entity WorldCellSceneBinder::cellRoot(const CellCoord& coord) const
{
    const auto it = m_roots.find(coord);
    return it != m_roots.end() ? it->second : Entity{};
}

} // namespace ge::world
