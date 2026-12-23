// engine/include/world/world_partition.h
// M7-01 World partition: a uniform grid of streamed cells.
//
// Design
//  - A cell is a square region of the world coordinate plane, identified by
//    integer `CellCoord` (x, z). Each cell's content is one cooked level
//    (`.gelevel`) produced by `gecook`; the runtime never parses a source
//    format (D-12). The partition itself is payload-agnostic: it moves bytes
//    and emits load/unload events on the main thread. `WorldCellSceneBinder`
//    turns those bytes into scene entities.
//  - Streaming is driven by *position and velocity*. The focus is projected
//    forward by `velocityLookAheadSeconds`; cells near either the current or
//    the predicted position are requested, and a larger unload radius supplies
//    hysteresis so a player walking along a cell border does not thrash.
//  - Loads run on the JobSystem. Unloads and the load-completion callbacks run
//    on the main thread under a strict per-frame budget: a configurable
//    millisecond allowance plus a hard callback/load/unload count. A frame
//    never spends more than the budget even if a hundred cells finish at once;
//    the remainder is deferred, and the deferred counts are exposed so the
//    telemetry (M7-11) can prove the budget held.
#pragma once

#include "core/job_system.h"
#include "ecs/Entity.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace ge
{
class Scene;
}

namespace ge::scene
{
class ComponentRegistry;
}

namespace ge::world
{

// Integer cell coordinate. The world cell `(x, z)` covers
// `[x*cellSize, (x+1)*cellSize) x [z*cellSize, (z+1)*cellSize)`.
struct CellCoord {
    std::int32_t x = 0;
    std::int32_t z = 0;

    bool operator==(const CellCoord&) const noexcept = default;
    auto operator<=>(const CellCoord&) const noexcept = default;
};

struct CellCoordHash {
    std::size_t operator()(const CellCoord& c) const noexcept
    {
        // Two large odd primes; the grid is small enough that this is
        // collision-free in practice and deterministic across platforms.
        return static_cast<std::size_t>(
                   static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.x)) * 0x9E3779B1ull) ^
               (static_cast<std::size_t>(
                    static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.z))) *
                0x85EBCA77ull);
    }
};

std::string cellFileName(const CellCoord& coord); // "cell_<x>_<z>.gelevel"
CellCoord cellFromWorld(const glm::dvec3& position, double cellSize) noexcept;
glm::dvec3 cellCenter(const CellCoord& coord, double cellSize) noexcept;

enum class CellState : std::uint8_t {
    Unloaded = 0,
    Queued = 1,
    Loading = 2,
    Loaded = 3,
    Unloading = 4,
    Failed = 5,
};

const char* cellStateName(CellState state) noexcept;

// Where the streamer should look. Both fields are world-space (D-13).
struct StreamingFocus {
    glm::dvec3 position{0.0};
    glm::dvec3 velocity{0.0};
};

struct WorldPartitionConfig {
    double cellSize = 256.0;
    // Load radius around the current and predicted focus.
    double loadRadius = 768.0;
    // Unload radius around the current focus. Must exceed loadRadius.
    double unloadRadius = 1024.0;
    // How far ahead velocity projects the load focus.
    double velocityLookAheadSeconds = 2.0;
    // Hard cap on cells resident at once (protects RAM when radii overlap).
    std::size_t maxResidentCells = 256;
    // How many loads may be in flight on worker threads.
    std::size_t maxInFlightLoads = 8;
    // Main-thread budgets. `mainThreadBudgetMs <= 0` disables the time cap
    // (the counts still apply); production configs always set a positive cap.
    double mainThreadBudgetMs = 1.5;
    std::size_t maxLoadsIssuedPerFrame = 4;
    std::size_t maxCompletionsPerFrame = 4;
    std::size_t maxUnloadsPerFrame = 4;
    // Failed cells are retried after this delay (seconds).
    double failedRetrySeconds = 5.0;
    // Coarse re-evaluation interval for desired-cell sets. The focus moving to
    // a new cell always triggers an immediate update.
    double desiredRefreshSeconds = 0.25;
};

struct CellLoadResult {
    bool ok = false;
    std::string error;
    std::vector<std::uint8_t> bytes;
    std::vector<std::uint64_t> dependencyIds;
};

// Cell storage. Implementations must be safe to call from multiple job
// threads: `load` is invoked off the main thread, `unload` on the main thread
// after the payload is released.
class IWorldCellSource
{
public:
    virtual ~IWorldCellSource() = default;
    virtual CellLoadResult load(const CellCoord& coord) = 0;
    virtual void unload(const CellCoord& /*coord*/) {}
    virtual std::string debugName() const
    {
        return "world-cell-source";
    }
};

// Deterministic in-memory source used by tests and by the capstone's
// procedural cell generator. Payloads are cooked `.gelevel` bytes.
class InMemoryWorldCellSource final : public IWorldCellSource
{
public:
    void setCell(const CellCoord& coord, std::vector<std::uint8_t> cookedLevelBytes);
    void removeCell(const CellCoord& coord);
    std::size_t cellCount() const;

    CellLoadResult load(const CellCoord& coord) override;
    void unload(const CellCoord& coord) override;
    std::string debugName() const override
    {
        return "in-memory-cells";
    }

    std::size_t unloadCount() const
    {
        return m_unloadCount;
    }

private:
    mutable std::mutex m_mutex;
    std::map<CellCoord, std::vector<std::uint8_t>> m_cells;
    std::size_t m_unloadCount = 0;
};

// Reads `root/cell_<x>_<z>.gelevel` from disk and validates the cooked level
// envelope. A missing or malformed file is a failed load, not a crash.
class DirectoryWorldCellSource final : public IWorldCellSource
{
public:
    explicit DirectoryWorldCellSource(std::filesystem::path root,
                                      std::size_t maxCellBytes = 64u * 1024u * 1024u);

    CellLoadResult load(const CellCoord& coord) override;
    std::string debugName() const override
    {
        return "directory-cells";
    }

    const std::filesystem::path& root() const noexcept
    {
        return m_root;
    }

private:
    std::filesystem::path m_root;
    std::size_t m_maxCellBytes;
};

// A resident cell. Payload bytes are released as soon as the cell begins
// unloading, before its unload callback runs.
struct WorldCell {
    CellCoord coord{};
    CellState state = CellState::Unloaded;
    std::vector<std::uint8_t> bytes;
    std::size_t byteSize = 0;
    float priority = 0.0f;
    std::string error;
    std::uint64_t generation = 0;
    double stateSinceSeconds = 0.0;
    double lastRequestedSeconds = 0.0;
    // Set by `requestCell` so a failed cell is retried on explicit demand.
    bool retryRequested = false;
};

struct WorldPartitionStats {
    std::size_t residentCells = 0;
    std::size_t queuedLoads = 0;
    std::size_t inFlightLoads = 0;
    std::size_t failedCells = 0;
    std::size_t residentBytes = 0;
    std::uint64_t cellsLoaded = 0;
    std::uint64_t cellsUnloaded = 0;
    std::uint64_t loadFailures = 0;
    std::uint64_t deferredCompletions = 0;
    std::uint64_t budgetSkippedLoads = 0;
    std::uint64_t budgetSkippedUnloads = 0;
    // Time spent on the main thread inside update(), measured over the last
    // frame and the maximum since construction.
    double lastMainThreadMs = 0.0;
    double maxMainThreadMs = 0.0;
};

// One completed load handed to the main thread. Exposed for tests.
struct CellStreamEvent {
    CellCoord coord{};
    const WorldCell* cell = nullptr;
};

class WorldPartition
{
public:
    WorldPartition(JobSystem& jobs, WorldPartitionConfig config = {});
    ~WorldPartition();

    WorldPartition(const WorldPartition&) = delete;
    WorldPartition& operator=(const WorldPartition&) = delete;
    WorldPartition(WorldPartition&&) = delete;
    WorldPartition& operator=(WorldPartition&&) = delete;

    void setSource(std::shared_ptr<IWorldCellSource> source);
    IWorldCellSource* source() const noexcept
    {
        return m_source.get();
    }

    const WorldPartitionConfig& config() const noexcept
    {
        return m_config;
    }

    void setFocus(const StreamingFocus& focus);
    const StreamingFocus& focus() const noexcept
    {
        return m_focus;
    }

    // Main-thread tick. Queues loads, drains at most the configured budget of
    // completions and unloads, and fires callbacks. Safe to call every frame.
    void update(double deltaSeconds);

    // Drives update() until every in-flight load has been processed and no
    // desired cell remains to load, ignoring the per-frame budget. Tests and
    // loading screens use this; a frame never should.
    void flush();

    // Stops streaming and releases every resident cell (level teardown).
    void clear();

    // Explicit request, bypassing radii (a teleport or a mission load).
    void requestCell(const CellCoord& coord);
    void cancelRequest(const CellCoord& coord);

    const WorldCell* findCell(const CellCoord& coord) const;
    const std::map<CellCoord, WorldCell>& cells() const noexcept
    {
        return m_cells;
    }
    std::size_t residentCellCount() const;
    bool isSettled() const;
    WorldPartitionStats stats() const;

    std::vector<CellCoord> desiredCells() const;

    void setOnCellLoaded(std::function<void(const WorldCell&)> callback)
    {
        m_onCellLoaded = std::move(callback);
    }
    void setOnCellUnloading(std::function<void(const WorldCell&)> callback)
    {
        m_onCellUnloading = std::move(callback);
    }
    void setOnCellFailed(std::function<void(const WorldCell&)> callback)
    {
        m_onCellFailed = std::move(callback);
    }

private:
    struct CompletedLoad {
        CellCoord coord{};
        CellLoadResult result;
        std::uint64_t generation = 0;
    };

    void refreshDesired();
    void queueLoads(double now, double deadlineSeconds, std::size_t& issued);
    void processCompleted(double deadlineSeconds);
    void unloadExcess(double now, double deadlineSeconds);
    // Cells that hold a resident slot: everything but Unloaded placeholders.
    std::size_t activeCellCount() const;
    // Makes room for the desired cell at `incomingRank` (its index in
    // m_desired) by unloading the lowest-priority resident that ranks below
    // it. Returns false when no resident ranks below it.
    bool evictForAdmission(std::size_t incomingRank,
                           const std::map<CellCoord, std::size_t>& desiredRank, double now,
                           std::size_t& evicted);
    void emitLoaded(WorldCell& cell);
    void emitFailed(WorldCell& cell);
    void releaseCell(WorldCell& cell);
    void pushDeadlineSkipped(bool unload);
    bool budgetExhausted(double deadlineSeconds) const;
    double nowSeconds() const;
    void updateStats(double elapsedMs);

    JobSystem& m_jobs;
    WorldPartitionConfig m_config;
    std::shared_ptr<IWorldCellSource> m_source;
    StreamingFocus m_focus{};
    bool m_hasFocus = false;

    std::map<CellCoord, WorldCell> m_cells;
    std::vector<CellCoord> m_desired;
    std::vector<CellCoord> m_explicit;
    std::vector<CompletedLoad> m_completed;
    std::mutex m_completedMutex;

    std::size_t m_inFlight = 0;
    std::uint64_t m_nextGeneration = 1;
    CellCoord m_lastFocusCell{};
    bool m_hasFocusCell = false;
    double m_lastDesiredRefresh = -1.0e30;
    double m_lastUpdateSeconds = 0.0;

    std::function<void(const WorldCell&)> m_onCellLoaded;
    std::function<void(const WorldCell&)> m_onCellUnloading;
    std::function<void(const WorldCell&)> m_onCellFailed;

    WorldPartitionStats m_stats{};
    std::uint64_t m_deferredCompletions = 0;
    std::uint64_t m_skippedLoads = 0;
    std::uint64_t m_skippedUnloads = 0;
};

// Instantiates streamed `.gelevel` payloads into a scene and destroys them on
// unload. Paths are prefixed with a per-cell id so two cells can contain the
// same document-local entity id without colliding in SceneEntityId maps.
class WorldCellSceneBinder
{
public:
    WorldCellSceneBinder(Scene& scene, const scene::ComponentRegistry& registry,
                         Entity parent = {});
    ~WorldCellSceneBinder();

    WorldCellSceneBinder(const WorldCellSceneBinder&) = delete;
    WorldCellSceneBinder& operator=(const WorldCellSceneBinder&) = delete;

    bool onCellLoaded(const WorldCell& cell, std::string* outError = nullptr);
    void onCellUnloading(const WorldCell& cell);

    std::size_t boundCellCount() const noexcept
    {
        return m_roots.size();
    }
    Entity cellRoot(const CellCoord& coord) const;
    std::uint64_t entityCount() const noexcept
    {
        return m_spawnedEntities;
    }

private:
    Scene& m_scene;
    const scene::ComponentRegistry& m_registry;
    Entity m_parent;
    std::map<CellCoord, Entity> m_roots;
    std::uint64_t m_spawnedEntities = 0;
};

std::uint64_t cellInstanceKey(const CellCoord& coord) noexcept;

} // namespace ge::world
