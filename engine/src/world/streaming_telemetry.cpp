// engine/src/world/streaming_telemetry.cpp
#include "world/streaming_telemetry.h"

#include "core/json.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <sstream>

#if defined(__linux__)
#include <unistd.h>
#endif

namespace ge::world
{
namespace
{

double percentile(std::vector<double> values, double fraction)
{
    if (values.empty()) {
        return 0.0;
    }
    std::sort(values.begin(), values.end());
    const double index = glm::clamp(fraction, 0.0, 1.0) * static_cast<double>(values.size() - 1);
    const std::size_t lo = static_cast<std::size_t>(std::floor(index));
    const std::size_t hi = std::min(lo + 1, values.size() - 1);
    const double t = index - static_cast<double>(lo);
    return values[lo] * (1.0 - t) + values[hi] * t;
}

double memorySlope(const std::vector<FrameTelemetry>& frames)
{
    if (frames.size() < 20) {
        return 0.0;
    }
    // Skip the first 10% (allocators, driver caches, the cook cache warming)
    // and fit a line through the settled portion of the soak.
    const std::size_t first = frames.size() / 10u;
    const double n = static_cast<double>(frames.size() - first);
    double sumX = 0.0;
    double sumY = 0.0;
    double sumXY = 0.0;
    double sumXX = 0.0;
    for (std::size_t i = first; i < frames.size(); ++i) {
        const double x = static_cast<double>(i - first);
        const double y = static_cast<double>(frames[i].residentRamBytes);
        sumX += x;
        sumY += y;
        sumXY += x * y;
        sumXX += x * x;
    }
    const double denominator = n * sumXX - sumX * sumX;
    if (std::abs(denominator) < 1.0e-9) {
        return 0.0;
    }
    return (n * sumXY - sumX * sumY) / denominator;
}

} // namespace

std::uint64_t StreamingTelemetry::processResidentBytes()
{
#if defined(__linux__)
    std::ifstream statm("/proc/self/statm");
    if (!statm) {
        return 0;
    }
    std::uint64_t totalPages = 0;
    std::uint64_t residentPages = 0;
    if (!(statm >> totalPages >> residentPages)) {
        return 0;
    }
    const long pageSize = ::sysconf(_SC_PAGESIZE);
    return residentPages * static_cast<std::uint64_t>(pageSize > 0 ? pageSize : 4096);
#else
    return 0;
#endif
}

StreamingTelemetry::StreamingTelemetry(TelemetryBudget budget) : m_budget(budget) {}

void StreamingTelemetry::reset()
{
    m_frames.clear();
    m_nextFrame = 0;
    m_totalFrames = 0;
}

void StreamingTelemetry::record(const FrameTelemetry& frame)
{
    ++m_totalFrames;
    const std::size_t capacity = std::max<std::size_t>(m_budget.maxStoredFrames, 1);
    if (m_frames.size() < capacity) {
        m_frames.push_back(frame);
        m_nextFrame = m_frames.size() % capacity;
        return;
    }
    m_frames[m_nextFrame] = frame;
    m_nextFrame = (m_nextFrame + 1) % capacity;
}

std::vector<FrameTelemetry> StreamingTelemetry::frames() const
{
    if (m_frames.size() < std::max<std::size_t>(m_budget.maxStoredFrames, 1)) {
        return m_frames; // the ring has not wrapped yet
    }
    // Full: the oldest frame is the next one to be overwritten.
    std::vector<FrameTelemetry> ordered;
    ordered.reserve(m_frames.size());
    ordered.insert(ordered.end(), m_frames.begin() + static_cast<std::ptrdiff_t>(m_nextFrame),
                   m_frames.end());
    ordered.insert(ordered.end(), m_frames.begin(),
                   m_frames.begin() + static_cast<std::ptrdiff_t>(m_nextFrame));
    return ordered;
}

TelemetrySummary StreamingTelemetry::summarize() const
{
    TelemetrySummary summary;
    summary.frames = m_totalFrames;
    if (m_frames.empty()) {
        summary.failures.push_back("no frames recorded");
        return summary;
    }
    std::vector<double> frameTimes;
    frameTimes.reserve(m_frames.size());
    double total = 0.0;
    double mainTotal = 0.0;
    for (const FrameTelemetry& frame : m_frames) {
        frameTimes.push_back(frame.frameTimeMs);
        total += frame.frameTimeMs;
        mainTotal += frame.cpuMainThreadMs;
        summary.durationSeconds += frame.frameTimeMs / 1000.0;
        summary.maxFrameMs = std::max(summary.maxFrameMs, frame.frameTimeMs);
        summary.maxMainThreadMs = std::max(summary.maxMainThreadMs, frame.cpuMainThreadMs);
        summary.peakRamBytes = std::max(summary.peakRamBytes, frame.residentRamBytes);
        summary.peakVramBytes = std::max(summary.peakVramBytes, frame.residentVramBytes);
        summary.peakResidentCellBytes =
            std::max(summary.peakResidentCellBytes, frame.residentCellBytes);
        summary.missingGeometryFrames += frame.missingGeometry > 0 ? 1 : 0;
        summary.maxMissingGeometry = std::max(summary.maxMissingGeometry, frame.missingGeometry);
        summary.maxFullSimulationAgents =
            std::max(summary.maxFullSimulationAgents, frame.fullSimulationAgents);
        summary.framesOverBudget += frame.frameTimeMs > m_budget.maxFrameMs ? 1 : 0;
        summary.framesOverTarget += frame.frameTimeMs > m_budget.targetFrameMs ? 1 : 0;
        if (frame.residentCells < summary.minResidentCells || summary.minResidentCells == 0) {
            summary.minResidentCells = frame.residentCells;
        }
        summary.maxResidentCells = std::max(summary.maxResidentCells, frame.residentCells);
    }
    summary.averageFrameMs = total / static_cast<double>(m_frames.size());
    summary.averageMainThreadMs = mainTotal / static_cast<double>(m_frames.size());
    summary.medianFrameMs = percentile(frameTimes, 0.5);
    summary.p95FrameMs = percentile(frameTimes, 0.95);
    summary.p99FrameMs = percentile(frameTimes, 0.99);
    // The fit needs chronological order: once the ring wraps, storage order
    // puts the newest frames first, and a steady leak fitted out of order can
    // even come out as a negative slope.
    summary.memorySlopeBytesPerFrame = memorySlope(frames());

    const auto minMax = [&](const auto& field) {
        auto bounds = std::minmax_element(
            m_frames.begin(), m_frames.end(),
            [&](const FrameTelemetry& a, const FrameTelemetry& b) { return a.*field < b.*field; });
        return std::pair{(*bounds.first).*field, (*bounds.second).*field};
    };
    const auto ped = minMax(&FrameTelemetry::pedestrians);
    const auto car = minMax(&FrameTelemetry::vehicles);
    summary.minPedestrians = ped.first;
    summary.maxPedestrians = ped.second;
    summary.minVehicles = car.first;
    summary.maxVehicles = car.second;

    if (summary.maxFrameMs > m_budget.maxFrameMs) {
        summary.failures.push_back("a frame exceeded the 25 ms budget");
    }
    if (m_budget.requireNoMissingGeometry && summary.missingGeometryFrames > 0) {
        summary.failures.push_back("geometry was missing from view");
    }
    if (m_budget.maxRamBytes > 0 && summary.peakRamBytes > m_budget.maxRamBytes) {
        summary.failures.push_back("resident RAM exceeded the budget");
    }
    if (m_budget.maxVramBytes > 0 && summary.peakVramBytes > m_budget.maxVramBytes) {
        summary.failures.push_back("resident VRAM exceeded the budget");
    }
    if (m_budget.maxMemorySlopeBytesPerFrame > 0.0 &&
        summary.memorySlopeBytesPerFrame > m_budget.maxMemorySlopeBytesPerFrame) {
        summary.failures.push_back("memory did not stay flat");
    }
    if (m_budget.requiredPedestrians > 0 && summary.maxPedestrians < m_budget.requiredPedestrians) {
        summary.failures.push_back("fewer than the required number of pedestrians");
    }
    if (m_budget.requiredVehicles > 0 && summary.maxVehicles < m_budget.requiredVehicles) {
        summary.failures.push_back("fewer than the required number of vehicles");
    }
    summary.passed = summary.failures.empty();
    return summary;
}

std::string StreamingTelemetry::toCsv() const
{
    std::ostringstream out;
    out << "frame,frame_ms,main_ms,gpu_ms,resident_cells,loading_cells,resident_cell_bytes,"
           "ram_bytes,vram_bytes,visible_objects,missing_geometry,pedestrians,vehicles,"
           "full_agents,camera_x,camera_y,camera_z\n";
    for (const FrameTelemetry& f : frames()) {
        out << f.frameIndex << ',' << f.frameTimeMs << ',' << f.cpuMainThreadMs << ',' << f.gpuMs
            << ',' << f.residentCells << ',' << f.loadingCells << ',' << f.residentCellBytes << ','
            << f.residentRamBytes << ',' << f.residentVramBytes << ',' << f.visibleObjects << ','
            << f.missingGeometry << ',' << f.pedestrians << ',' << f.vehicles << ','
            << f.fullSimulationAgents << ',' << f.cameraX << ',' << f.cameraY << ',' << f.cameraZ
            << '\n';
    }
    return out.str();
}

std::string StreamingTelemetry::toJson() const
{
    const TelemetrySummary summary = summarize();
    json::Value root = json::Value::object();
    root.set("frames", json::Value::fromUInt(summary.frames));
    root.set("durationSeconds", json::Value::fromDouble(summary.durationSeconds));
    root.set("averageFrameMs", json::Value::fromDouble(summary.averageFrameMs));
    root.set("medianFrameMs", json::Value::fromDouble(summary.medianFrameMs));
    root.set("p95FrameMs", json::Value::fromDouble(summary.p95FrameMs));
    root.set("p99FrameMs", json::Value::fromDouble(summary.p99FrameMs));
    root.set("maxFrameMs", json::Value::fromDouble(summary.maxFrameMs));
    root.set("framesOverBudget", json::Value::fromUInt(summary.framesOverBudget));
    root.set("framesOverTarget", json::Value::fromUInt(summary.framesOverTarget));
    root.set("maxMainThreadMs", json::Value::fromDouble(summary.maxMainThreadMs));
    root.set("peakRamBytes", json::Value::fromUInt(summary.peakRamBytes));
    root.set("peakVramBytes", json::Value::fromUInt(summary.peakVramBytes));
    root.set("peakResidentCellBytes", json::Value::fromUInt(summary.peakResidentCellBytes));
    root.set("minResidentCells", json::Value::fromUInt(summary.minResidentCells));
    root.set("maxResidentCells", json::Value::fromUInt(summary.maxResidentCells));
    root.set("memorySlopeBytesPerFrame", json::Value::fromDouble(summary.memorySlopeBytesPerFrame));
    root.set("missingGeometryFrames", json::Value::fromUInt(summary.missingGeometryFrames));
    root.set("maxMissingGeometry", json::Value::fromUInt(summary.maxMissingGeometry));
    root.set("minPedestrians", json::Value::fromUInt(summary.minPedestrians));
    root.set("maxPedestrians", json::Value::fromUInt(summary.maxPedestrians));
    root.set("minVehicles", json::Value::fromUInt(summary.minVehicles));
    root.set("maxVehicles", json::Value::fromUInt(summary.maxVehicles));
    root.set("maxFullSimulationAgents", json::Value::fromUInt(summary.maxFullSimulationAgents));
    root.set("passed", json::Value::boolean(summary.passed));
    json::Value failures = json::Value::array();
    for (const std::string& failure : summary.failures) {
        failures.push(json::Value::string(failure));
    }
    root.set("failures", std::move(failures));
    root.sortMembers(true);
    return json::write(root);
}

// ---------------------------------------------------------------------------
// Capture paths
// ---------------------------------------------------------------------------
double CapturePath::lengthMeters() const
{
    double length = 0.0;
    for (std::size_t i = 0; i + 1 < waypoints.size(); ++i) {
        length += glm::length(waypoints[i + 1].position - waypoints[i].position);
    }
    if (loop && waypoints.size() > 2) {
        length += glm::length(waypoints.front().position - waypoints.back().position);
    }
    return length;
}

void CapturePath::sample(double distanceMeters, glm::dvec3& outPosition,
                         glm::dvec3& outVelocity) const
{
    if (waypoints.empty()) {
        outPosition = glm::dvec3(0.0);
        outVelocity = glm::dvec3(0.0);
        return;
    }
    if (waypoints.size() == 1) {
        outPosition = waypoints[0].position;
        outVelocity = glm::dvec3(0.0);
        return;
    }
    const double total = lengthMeters();
    double remaining = total > 0.0 ? std::fmod(std::max(distanceMeters, 0.0), total) : 0.0;
    for (std::size_t i = 0; i < waypoints.size(); ++i) {
        const CaptureWaypoint& a = waypoints[i];
        const bool last = i + 1 >= waypoints.size();
        if (last && !loop) {
            outPosition = a.position;
            outVelocity = glm::dvec3(0.0);
            return;
        }
        const CaptureWaypoint& b = waypoints[(i + 1) % waypoints.size()];
        const glm::dvec3 segment = b.position - a.position;
        const double segmentLength = glm::length(segment);
        if (segmentLength < 1.0e-9) {
            continue;
        }
        if (remaining <= segmentLength || i + 1 == waypoints.size()) {
            const double t = glm::clamp(remaining / segmentLength, 0.0, 1.0);
            outPosition = a.position + segment * t;
            outVelocity = glm::normalize(segment) * static_cast<double>(a.speedMetersPerSecond);
            return;
        }
        remaining -= segmentLength;
    }
    outPosition = waypoints.back().position;
    outVelocity = glm::dvec3(0.0);
}

CapturePath makeFlyThroughPath(const glm::dvec3& worldCenter, float sideMeters,
                               float altitudeMeters, float speedMetersPerSecond)
{
    CapturePath path;
    path.name = "fly-through";
    path.loop = true;
    const double half = static_cast<double>(sideMeters) * 0.5;
    const double y = static_cast<double>(altitudeMeters);
    const glm::dvec3 center = worldCenter;
    path.waypoints = {
        {center + glm::dvec3(-half, y, -half), center, speedMetersPerSecond},
        {center + glm::dvec3(half, y, -half), center, speedMetersPerSecond},
        {center + glm::dvec3(half, y, half), center, speedMetersPerSecond},
        {center + glm::dvec3(-half, y, half), center, speedMetersPerSecond},
    };
    return path;
}

CapturePath makeDriveThroughPath(const glm::dvec3& worldCenter, float sideMeters,
                                 float speedMetersPerSecond)
{
    CapturePath path;
    path.name = "drive-through";
    path.loop = true;
    const double half = static_cast<double>(sideMeters) * 0.5;
    const glm::dvec3 center = worldCenter;
    path.waypoints = {
        {center + glm::dvec3(-half, 2.0, -half), center, speedMetersPerSecond},
        {center + glm::dvec3(half, 2.0, -half), center, speedMetersPerSecond},
        {center + glm::dvec3(half, 2.0, half), center, speedMetersPerSecond},
        {center + glm::dvec3(-half, 2.0, half), center, speedMetersPerSecond},
    };
    return path;
}

CaptureResult CaptureHarness::run(const CapturePath& path, double durationSeconds,
                                  double fixedDeltaSeconds, const CaptureStep& step)
{
    CaptureResult result;
    result.pathName = path.name;
    m_telemetry.reset();
    const double dt = std::max(fixedDeltaSeconds, 1.0 / 240.0);
    const double duration = std::max(durationSeconds, 0.0);
    double distance = 0.0;
    double elapsed = 0.0;
    std::uint64_t frame = 0;
    const auto start = std::chrono::steady_clock::now();
    while (elapsed < duration) {
        glm::dvec3 position{0.0};
        glm::dvec3 velocity{0.0};
        path.sample(distance, position, velocity);
        const double speed = glm::length(velocity);
        const float frameDelta = static_cast<float>(std::min(dt, duration - elapsed));
        FrameTelemetry sample = step(position, velocity, frameDelta);
        sample.frameIndex = frame++;
        if (sample.residentRamBytes == 0) {
            sample.residentRamBytes = StreamingTelemetry::processResidentBytes();
        }
        sample.cameraX = position.x;
        sample.cameraY = position.y;
        sample.cameraZ = position.z;
        m_telemetry.record(sample);
        distance += speed * static_cast<double>(frameDelta);
        elapsed += static_cast<double>(frameDelta);
        if (frame > 1000000) {
            break;
        }
    }
    result.distanceMeters = distance;
    result.wallSeconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    result.summary = m_telemetry.summarize();
    result.csv = m_telemetry.toCsv();
    result.json = m_telemetry.toJson();
    return result;
}

bool writeCaptureReport(const std::string& directory, const CaptureResult& result,
                        std::string* outError)
{
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) {
        if (outError != nullptr) {
            *outError = "cannot create capture directory: " + error.message();
        }
        return false;
    }
    const std::string base = directory + "/" + result.pathName;
    const auto writeAtomic = [&](const std::string& path, const std::string& contents) {
        const std::string temporary = path + ".tmp";
        {
            std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
            if (!out) {
                return false;
            }
            out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
            if (!out) {
                return false;
            }
        }
        std::filesystem::rename(temporary, path, error);
        return !error;
    };
    if (!writeAtomic(base + ".json", result.json) || !writeAtomic(base + ".csv", result.csv)) {
        if (outError != nullptr) {
            *outError = "cannot write capture report";
        }
        return false;
    }
    return true;
}

} // namespace ge::world
