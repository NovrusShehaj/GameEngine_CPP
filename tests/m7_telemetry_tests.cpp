// tests/m7_telemetry_tests.cpp
// M7-11 telemetry summaries, memory-flatness gates and capture harness.
#include "core/json.h"
#include "testing_framework.h"
#include "world/streaming_telemetry.h"

#include <cmath>
#include <string>

using namespace ge;
using namespace ge::world;

namespace
{

FrameTelemetry frame(double frameMs, std::uint64_t ram, std::uint32_t missing = 0)
{
    FrameTelemetry f;
    f.frameTimeMs = frameMs;
    f.cpuMainThreadMs = 1.0;
    f.residentCells = 9;
    f.loadingCells = 0;
    f.residentCellBytes = 4096;
    f.residentRamBytes = ram;
    f.residentVramBytes = 1024;
    f.visibleObjects = 100;
    f.missingGeometry = missing;
    f.pedestrians = 200;
    f.vehicles = 100;
    f.fullSimulationAgents = 40;
    return f;
}

} // namespace

TEST_CASE("M7-11 telemetry reports frame percentiles, spikes and budget failures")
{
    StreamingTelemetry telemetry;
    for (int i = 0; i < 99; ++i) {
        telemetry.record(frame(16.0, std::uint64_t{1024} * 1024 * 100));
    }
    telemetry.record(frame(32.0, std::uint64_t{1024} * 1024 * 100));
    const TelemetrySummary summary = telemetry.summarize();
    CHECK(summary.frames == 100);
    CHECK(summary.maxFrameMs == 32.0);
    CHECK(summary.framesOverBudget == 1);
    CHECK(summary.p95FrameMs >= 16.0);
    CHECK(summary.p95FrameMs < 32.0);
    CHECK(summary.peakRamBytes == 104857600u);
    CHECK(summary.maxPedestrians == 200);
    CHECK(summary.maxVehicles == 100);
    CHECK(!summary.passed);
    CHECK(!summary.failures.empty());

    StreamingTelemetry clean;
    for (int i = 0; i < 100; ++i) {
        clean.record(frame(16.0, 1000u, 0));
    }
    CHECK(clean.summarize().passed);
}

TEST_CASE("M7-11 telemetry detects leaks, missing geometry and population shortfalls")
{
    StreamingTelemetry leak;
    for (int i = 0; i < 100; ++i) {
        leak.record(frame(16.0, 1000u + static_cast<std::uint64_t>(i) * 10000u));
    }
    const TelemetrySummary leakSummary = leak.summarize();
    CHECK(leakSummary.memorySlopeBytesPerFrame > 9000.0);
    CHECK(!leakSummary.passed);

    StreamingTelemetry flat;
    for (int i = 0; i < 100; ++i) {
        flat.record(frame(16.0, 100000u + static_cast<std::uint64_t>(i % 2) * 16u));
    }
    const TelemetrySummary flatSummary = flat.summarize();
    CHECK(std::abs(flatSummary.memorySlopeBytesPerFrame) < 1.0);
    CHECK(flatSummary.passed);

    StreamingTelemetry missing;
    for (int i = 0; i < 10; ++i) {
        missing.record(frame(16.0, 1000u, i == 5 ? 3 : 0));
    }
    CHECK(!missing.summarize().passed);

    StreamingTelemetry sparse;
    for (int i = 0; i < 10; ++i) {
        FrameTelemetry f = frame(16.0, 1000u);
        f.pedestrians = 10;
        f.vehicles = 2;
        sparse.record(f);
    }
    CHECK(!sparse.summarize().passed);

    StreamingTelemetry overBudget;
    for (int i = 0; i < 10; ++i) {
        FrameTelemetry f = frame(16.0, 1000u);
        f.residentVramBytes = 5ull * 1024ull * 1024ull * 1024ull;
        overBudget.record(f);
    }
    CHECK(!overBudget.summarize().passed);
}

TEST_CASE("M7-11 telemetry serializes canonical JSON and CSV")
{
    StreamingTelemetry telemetry;
    telemetry.record(frame(15.5, 123456u));
    telemetry.record(frame(16.5, 123457u));
    const std::string jsonText = telemetry.toJson();
    json::Value value;
    std::string error;
    REQUIRE(json::parse(jsonText, value, &error));
    const json::Value* frames = value.find("frames");
    REQUIRE(frames != nullptr);
    std::uint64_t count = 0;
    CHECK(frames->getUInt64(count));
    CHECK(count == 2);
    const std::string csv = telemetry.toCsv();
    CHECK(csv.find("frame,frame_ms") != std::string::npos);
    CHECK(csv.find("15.5") != std::string::npos);
    CHECK(csv.find("16.5") != std::string::npos);
}

TEST_CASE("M7-11 fly and drive paths have the expected length and speed")
{
    const CapturePath fly = makeFlyThroughPath(glm::dvec3(0.0), 4000.0f, 150.0f, 50.0f);
    CHECK(fly.waypoints.size() == 4);
    CHECK(std::abs(fly.lengthMeters() - 16000.0) < 0.1);
    glm::dvec3 position{0.0};
    glm::dvec3 velocity{0.0};
    fly.sample(0.0, position, velocity);
    CHECK(std::abs(position.y - 150.0) < 0.01);
    CHECK(std::abs(glm::length(velocity) - 50.0) < 0.01);
    fly.sample(5000.0, position, velocity);
    CHECK(position.x > 0.0 || position.z > 0.0);

    const CapturePath drive = makeDriveThroughPath(glm::dvec3(0.0), 4000.0f, 55.5556f);
    CHECK(drive.waypoints.size() == 4);
    CHECK(std::abs(drive.lengthMeters() - 16000.0) < 0.1);
    drive.sample(0.0, position, velocity);
    CHECK(std::abs(static_cast<float>(position.y) - 2.0f) < 0.01f);
    CHECK(std::abs(glm::length(velocity) - 55.5556) < 0.01);
}

TEST_CASE("M7-11 capture harness runs a path and records the expected frame count")
{
    CaptureHarness harness;
    double simulated = 0.0;
    const CaptureResult result =
        harness.run(makeDriveThroughPath(glm::dvec3(0.0), 4000.0f), 2.0, 1.0 / 60.0,
                    [&](const glm::dvec3& focus, const glm::dvec3& velocity, float dt) {
                        simulated += static_cast<double>(dt);
                        CHECK(glm::length(focus) >= 0.0);
                        CHECK(glm::length(velocity) > 0.0);
                        return frame(16.0, 1000u);
                    });
    CHECK(result.summary.frames >= 119);
    CHECK(result.summary.frames <= 121);
    CHECK(std::abs(simulated - 2.0) < 1.0 / 60.0);
    CHECK(result.summary.passed);
    CHECK(!result.csv.empty());
    CHECK(result.distanceMeters > 100.0);
    CHECK(result.json.find("\"passed\": true") != std::string::npos);
}
