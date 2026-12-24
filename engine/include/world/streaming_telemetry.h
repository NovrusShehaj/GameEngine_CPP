// engine/include/world/streaming_telemetry.h
// M7-11 streaming and memory telemetry for automated open-world captures.
//
// The recorder is deliberately independent of the renderer: a headless CI job
// can feed it the same frame samples the reference machine produces, and the
// summary answers the Capstone B questions directly:
//  - did any frame exceed 25 ms?
//  - was geometry missing from view?
//  - did resident RAM/VRAM stay under the budget?
//  - over a long soak, is memory flat (near-zero slope)?
//  - how much time did the main thread spend in streaming?
#pragma once

#include "world/origin.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ge::world
{

struct FrameTelemetry {
    std::uint64_t frameIndex = 0;
    double frameTimeMs = 0.0;
    double cpuMainThreadMs = 0.0;
    double gpuMs = 0.0;
    std::uint32_t residentCells = 0;
    std::uint32_t loadingCells = 0;
    std::uint64_t residentCellBytes = 0;
    std::uint64_t residentRamBytes = 0;
    std::uint64_t residentVramBytes = 0;
    std::uint32_t visibleObjects = 0;
    std::uint32_t missingGeometry = 0;
    std::uint32_t pedestrians = 0;
    std::uint32_t vehicles = 0;
    std::uint32_t fullSimulationAgents = 0;
    double cameraX = 0.0;
    double cameraY = 0.0;
    double cameraZ = 0.0;
};

struct TelemetryBudget {
    double targetFrameMs = 16.667;
    double maxFrameMs = 25.0; // no single frame over this in the drive gate
    std::uint64_t maxRamBytes = 6ull * 1024ull * 1024ull * 1024ull;
    std::uint64_t maxVramBytes = 4ull * 1024ull * 1024ull * 1024ull;
    // Allowed linear memory growth over the soak. 0.0 disables the check.
    double maxMemorySlopeBytesPerFrame = 1024.0;
    std::uint32_t requiredPedestrians = 200;
    std::uint32_t requiredVehicles = 100;
    bool requireNoMissingGeometry = true;
    // The recorder keeps a bounded ring of frames so a multi-hour soak does
    // not itself grow memory. Percentiles and min/max are computed over the
    // ring; `frames` still counts every frame seen.
    std::size_t maxStoredFrames = 65536;
};

struct TelemetrySummary {
    std::uint64_t frames = 0;
    double durationSeconds = 0.0;
    double averageFrameMs = 0.0;
    double medianFrameMs = 0.0;
    double p95FrameMs = 0.0;
    double p99FrameMs = 0.0;
    double maxFrameMs = 0.0;
    std::uint64_t framesOverBudget = 0;
    std::uint64_t framesOverTarget = 0;
    double averageMainThreadMs = 0.0;
    double maxMainThreadMs = 0.0;
    std::uint64_t peakRamBytes = 0;
    std::uint64_t peakVramBytes = 0;
    std::uint64_t peakResidentCellBytes = 0;
    std::uint32_t minResidentCells = 0;
    std::uint32_t maxResidentCells = 0;
    double memorySlopeBytesPerFrame = 0.0;
    std::uint64_t missingGeometryFrames = 0;
    std::uint32_t maxMissingGeometry = 0;
    std::uint32_t minPedestrians = 0;
    std::uint32_t maxPedestrians = 0;
    std::uint32_t minVehicles = 0;
    std::uint32_t maxVehicles = 0;
    std::uint32_t maxFullSimulationAgents = 0;
    bool passed = false;
    std::vector<std::string> failures;
};

class StreamingTelemetry
{
public:
    explicit StreamingTelemetry(TelemetryBudget budget = {});

    void reset();
    void record(const FrameTelemetry& frame);
    // The stored frames, oldest first. Once more than maxStoredFrames have been
    // recorded the storage is a ring, so its physical order is not
    // chronological.
    std::vector<FrameTelemetry> frames() const;
    TelemetrySummary summarize() const;

    std::string toCsv() const;
    std::string toJson() const;

    const TelemetryBudget& budget() const noexcept
    {
        return m_budget;
    }

    // Linux process RSS, or 0 when unavailable. Exposed for the capture tool.
    static std::uint64_t processResidentBytes();

private:
    TelemetryBudget m_budget;
    std::vector<FrameTelemetry> m_frames;
    std::size_t m_nextFrame = 0;
    std::uint64_t m_totalFrames = 0;
};

// ---------------------------------------------------------------------------
// Capture paths and harness
// ---------------------------------------------------------------------------
struct CaptureWaypoint {
    glm::dvec3 position{0.0};
    glm::dvec3 lookAt{0.0};
    float speedMetersPerSecond = 25.0f;
};

struct CapturePath {
    std::string name;
    std::vector<CaptureWaypoint> waypoints;
    bool loop = false;

    double lengthMeters() const;
    // Position and velocity after `distance` metres along the path.
    void sample(double distanceMeters, glm::dvec3& outPosition, glm::dvec3& outVelocity) const;
};

// A 4 x 4 km fly-through at 150 m altitude, and a road-level drive at 200 km/h.
CapturePath makeFlyThroughPath(const glm::dvec3& worldCenter = glm::dvec3(0.0),
                               float sideMeters = 4000.0f, float altitudeMeters = 150.0f,
                               float speedMetersPerSecond = 55.0f);
CapturePath makeDriveThroughPath(const glm::dvec3& worldCenter = glm::dvec3(0.0),
                                 float sideMeters = 4000.0f, float speedMetersPerSecond = 55.5556f);

struct CaptureResult {
    std::string pathName;
    TelemetrySummary summary;
    double distanceMeters = 0.0;
    double wallSeconds = 0.0;
    std::string csv;
    std::string json;
};

// `step` advances one frame: it receives the focus position, velocity, and
// delta seconds, updates streaming/population/environment, and returns the
// telemetry sample for that frame. The harness does not know how the world is
// rendered, so the same path runs headless in CI and on the reference machine.
using CaptureStep = std::function<FrameTelemetry(const glm::dvec3& focus,
                                                 const glm::dvec3& velocity, float deltaSeconds)>;

class CaptureHarness
{
public:
    explicit CaptureHarness(TelemetryBudget budget = {}) : m_telemetry(budget) {}

    CaptureResult run(const CapturePath& path, double durationSeconds, double fixedDeltaSeconds,
                      const CaptureStep& step);

private:
    StreamingTelemetry m_telemetry;
};

// Writes the three capture artifacts atomically. Returns false on I/O error.
bool writeCaptureReport(const std::string& directory, const CaptureResult& result,
                        std::string* outError = nullptr);

} // namespace ge::world
