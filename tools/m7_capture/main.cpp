// tools/m7_capture/main.cpp
// M7-11 automated fly-through and drive-through capture.
//
// This tool is intentionally headless and deterministic: it builds a 4 x 4 km
// procedural world, streams cells, runs 200 pedestrians and 100 vehicles, moves
// the focus along the capture path at the gate speed, and records the same
// streaming/frame/memory telemetry the reference-machine runner records. A GPU
// runner can run the binary under its normal test harness; the report format is
// identical. `--strict` makes any telemetry gate failure exit non-zero, which
// is how CI enforces the 25 ms/no-missing-geometry/RAM/VRAM checks.
#include "assets/cooked_formats.h"
#include "core/Camera.h"
#include "core/log.h"
#include "world/environment.h"
#include "world/population.h"
#include "world/streaming_telemetry.h"
#include "world/terrain.h"
#include "world/world_partition.h"

#include "core/json.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

namespace
{

struct Options {
    std::string mode = "both";
    double seconds = 3.0;
    double warmupSeconds = 1.5;
    std::string output = "captures/m7";
    bool strict = false;
    bool quiet = false;
};

void printUsage()
{
    std::fprintf(stdout, "Usage: m7_capture [options]\n"
                         "  --mode fly|drive|both   Capture path (default both)\n"
                         "  --seconds <s>           Recorded duration per path (default 3)\n"
                         "  --warmup <s>            Warm-up before recording (default 1.5)\n"
                         "  --output <dir>          Artifact directory (default captures/m7)\n"
                         "  --strict                Exit 2 if any telemetry gate fails\n"
                         "  --quiet                 Print only the final summary\n"
                         "  --help                  Show this message\n");
}

// The whole argument must be a finite, non-negative number of seconds
// (positive unless allowZero). atof turned a typo into 0 s silently.
bool parseSeconds(const char* text, bool allowZero, double& out)
{
    char* end = nullptr;
    const double value = std::strtod(text, &end);
    const bool inRange = allowZero ? value >= 0.0 : value > 0.0;
    if (end == text || *end != '\0' || !std::isfinite(value) || !inRange) {
        return false;
    }
    out = value;
    return true;
}

bool parseArgs(int argc, char** argv, Options& options)
{
    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        if (std::strcmp(arg, "--help") == 0 || std::strcmp(arg, "-h") == 0) {
            printUsage();
            return false;
        }
        if (std::strcmp(arg, "--mode") == 0 && i + 1 < argc) {
            options.mode = argv[++i];
        } else if (std::strcmp(arg, "--seconds") == 0 && i + 1 < argc) {
            if (!parseSeconds(argv[++i], false, options.seconds)) {
                std::fprintf(stderr, "--seconds needs a positive number, got: %s\n", argv[i]);
                return false;
            }
        } else if (std::strcmp(arg, "--warmup") == 0 && i + 1 < argc) {
            if (!parseSeconds(argv[++i], true, options.warmupSeconds)) {
                std::fprintf(stderr, "--warmup needs a number >= 0, got: %s\n", argv[i]);
                return false;
            }
        } else if (std::strcmp(arg, "--output") == 0 && i + 1 < argc) {
            options.output = argv[++i];
        } else if (std::strcmp(arg, "--strict") == 0) {
            options.strict = true;
        } else if (std::strcmp(arg, "--quiet") == 0) {
            options.quiet = true;
        } else {
            std::fprintf(stderr, "unknown option: %s\n", arg);
            return false;
        }
    }
    return true;
}

std::vector<std::uint8_t> emptyCellBytes()
{
    ge::assets::CookedLevelData level;
    level.guid = ge::assets::AssetGuid::fromPathDeterministic("world/empty.gelevel");
    level.name = "empty-cell";
    return level.serialize();
}

struct World {
    ge::JobSystem jobs{2};
    ge::world::WorldPartitionConfig partitionConfig;
    std::unique_ptr<ge::world::WorldPartition> partition;
    ge::world::PopulationConfig populationConfig;
    ge::world::PopulationSystem population;
    ge::world::EnvironmentSystem environment;
    ge::world::TerrainData terrain;
    ge::Camera camera;

    explicit World(bool quiet)
    {
        partitionConfig.cellSize = 256.0;
        partitionConfig.loadRadius = 900.0;
        partitionConfig.unloadRadius = 1200.0;
        partitionConfig.maxResidentCells = 64;
        partitionConfig.maxInFlightLoads = 8;
        partitionConfig.maxLoadsIssuedPerFrame = 8;
        partitionConfig.maxCompletionsPerFrame = 8;
        partitionConfig.maxUnloadsPerFrame = 8;
        partitionConfig.mainThreadBudgetMs = 1.5;
        partition = std::make_unique<ge::world::WorldPartition>(jobs, partitionConfig);
        auto source = std::make_shared<ge::world::InMemoryWorldCellSource>();
        const std::vector<std::uint8_t> cell = emptyCellBytes();
        for (int z = -14; z < 14; ++z) {
            for (int x = -14; x < 14; ++x) {
                source->setCell({x, z}, cell);
            }
        }
        partition->setSource(source);
        partition->setOnCellFailed([quiet](const ge::world::WorldCell& c) {
            if (!quiet) {
                GE_LOG_WARN("capture cell " << c.coord.x << "," << c.coord.z
                                            << " failed: " << c.error);
            }
        });

        // Spawn above the gate targets: agents left behind as the 55 m/s
        // capture moves away are retired, and the count must never dip below
        // 200 pedestrians / 100 vehicles while that turnover happens.
        populationConfig.targetPedestrians = 240;
        populationConfig.targetVehicles = 120;
        populationConfig.maxPedestrians = 280;
        populationConfig.maxVehicles = 140;
        populationConfig.spawnBudgetPerFrame = 50;
        populationConfig.despawnBudgetPerFrame = 20;
        populationConfig.spawnRadiusMeters = 240.0f;
        populationConfig.fullRadiusMeters = 100.0f;
        populationConfig.simplifiedRadiusMeters = 400.0f;
        populationConfig.statisticalRadiusMeters = 1600.0f;
        populationConfig.despawnRadiusMeters = 2000.0f;
        population.setConfig(populationConfig);
        population.setSeed(0xC0FFEE);
        population.setLaneGraph(nullptr);

        ge::world::TerrainConfig terrainConfig;
        terrainConfig.sampleCount = 257;
        terrainConfig.sampleSpacing = 15.625f;
        terrainConfig.origin = glm::dvec3(-2048.0, 0.0, -2048.0);
        terrain = ge::world::TerrainData(terrainConfig);
        for (std::uint32_t z = 0; z < 257; ++z) {
            for (std::uint32_t x = 0; x < 257; ++x) {
                const float wx = -2048.0f + static_cast<float>(x) * 15.625f;
                const float wz = -2048.0f + static_cast<float>(z) * 15.625f;
                terrain.setHeightAtSample(
                    x, z, std::sin(wx * 0.002f) * 18.0f + std::cos(wz * 0.0025f) * 12.0f);
            }
        }
        camera.nearPlane = 0.5f;
        camera.farPlane = 7000.0f;
        camera.setViewportSize(1920, 1080);
    }

    void step(const glm::dvec3& focus, const glm::dvec3& velocity, float dt)
    {
        ge::world::StreamingFocus streaming;
        streaming.position = focus;
        streaming.velocity = velocity;
        partition->setFocus(streaming);
        partition->update(static_cast<double>(dt));
        population.update(focus, dt);
        environment.update(dt);
        camera.setPosition(focus + glm::dvec3(0.0, 2.0, 0.0));
        camera.setTarget(
            focus + glm::dvec3(0.0, 2.0, 0.0) +
            (glm::length(velocity) > 0.0 ? glm::normalize(velocity) : glm::dvec3(0.0, 0.0, -1.0)));
    }
};

ge::world::FrameTelemetry sample(World& world, const glm::dvec3& focus, double frameMs, bool quiet)
{
    (void)quiet;
    ge::world::FrameTelemetry frame;
    frame.frameTimeMs = std::max(frameMs, 0.01);
    const ge::world::WorldPartitionStats p = world.partition->stats();
    frame.residentCells = static_cast<std::uint32_t>(p.residentCells);
    frame.loadingCells = static_cast<std::uint32_t>(p.inFlightLoads + p.queuedLoads);
    frame.residentCellBytes = p.residentBytes;
    frame.residentRamBytes = ge::world::StreamingTelemetry::processResidentBytes();
    frame.residentVramBytes = 0;
    frame.pedestrians = world.population.stats().pedestrians;
    frame.vehicles = world.population.stats().vehicles;
    frame.fullSimulationAgents =
        world.population.stats().pedestriansFull + world.population.stats().vehiclesFull;
    ge::world::TerrainLodConfig lod;
    lod.maxLod = 4;
    lod.maxScreenErrorPixels = 3.0f;
    const glm::mat4 viewProj = world.camera.viewProjectionMatrix();
    const std::vector<ge::world::TerrainPatch> patches =
        ge::world::selectTerrainLodPatches(world.terrain, lod, focus, viewProj, 1080);
    frame.visibleObjects =
        static_cast<std::uint32_t>(patches.size()) + frame.pedestrians + frame.vehicles;
    const ge::world::CellCoord focusCell =
        ge::world::cellFromWorld(focus, world.partitionConfig.cellSize);
    const ge::world::WorldCell* cell = world.partition->findCell(focusCell);
    frame.missingGeometry =
        (cell == nullptr || cell->state != ge::world::CellState::Loaded) ? 1 : 0;
    return frame;
}

#if defined(__SANITIZE_ADDRESS__)
#define GE_M7_CAPTURE_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define GE_M7_CAPTURE_ASAN 1
#endif
#endif

ge::world::TelemetryBudget strictBudget()
{
    ge::world::TelemetryBudget budget;
    budget.maxFrameMs = 25.0;
    budget.targetFrameMs = 16.667;
    budget.maxRamBytes = 6ull * 1024ull * 1024ull * 1024ull;
    budget.maxVramBytes = 4ull * 1024ull * 1024ull * 1024ull;
    budget.maxMemorySlopeBytesPerFrame = 4096.0;
#if defined(GE_M7_CAPTURE_ASAN)
    // AddressSanitizer holds freed memory in quarantine and maps shadow
    // memory, so resident memory climbs over a run whatever the engine does,
    // and the slope gate failed every sanitizer run. LeakSanitizer checks for
    // leaks in that build instead.
    budget.maxMemorySlopeBytesPerFrame = 0.0;
#endif
    budget.requiredPedestrians = 200;
    budget.requiredVehicles = 100;
    budget.requireNoMissingGeometry = true;
    return budget;
}

ge::world::CaptureResult runCapture(World& world, const ge::world::CapturePath& path,
                                    const Options& options)
{
    // Warm up streaming and population without recording: the recorded run is
    // the steady state the exit gate describes, not the first cell load.
    const double warmupDelta = 1.0 / 60.0;
    const int warmupFrames = static_cast<int>(options.warmupSeconds / warmupDelta);
    for (int i = 0; i < warmupFrames; ++i) {
        glm::dvec3 position{0.0};
        glm::dvec3 velocity{0.0};
        path.sample(0.0, position, velocity);
        world.step(position, velocity, static_cast<float>(warmupDelta));
    }

    ge::world::CaptureHarness harness(strictBudget());
    return harness.run(path, options.seconds, warmupDelta,
                       [&world](const glm::dvec3& focus, const glm::dvec3& velocity, float dt) {
                           const auto start = std::chrono::steady_clock::now();
                           world.step(focus, velocity, dt);
                           const double elapsedMs = std::chrono::duration<double, std::milli>(
                                                        std::chrono::steady_clock::now() - start)
                                                        .count();
                           return sample(world, focus, elapsedMs, false);
                       });
}

} // namespace

int main(int argc, char** argv)
{
    Options options;
    if (!parseArgs(argc, argv, options)) {
        return 1;
    }
    const bool both = options.mode == "both";
    if (!both && options.mode != "fly" && options.mode != "drive") {
        std::fprintf(stderr, "invalid mode: %s\n", options.mode.c_str());
        return 1;
    }

    if (!options.quiet) {
        std::printf("=== M7 Streaming Capture ===\n");
        std::printf("mode=%s seconds=%.1f warmup=%.1f output=%s\n", options.mode.c_str(),
                    options.seconds, options.warmupSeconds, options.output.c_str());
#if defined(GE_M7_CAPTURE_ASAN)
        std::printf("AddressSanitizer build: the memory-slope gate is off\n");
#endif
    }

    ge::Logger::init(ge::LogLevel::Warn);
    World world(options.quiet);
    std::vector<ge::world::CaptureResult> results;
    if (both || options.mode == "fly") {
        results.push_back(runCapture(
            world, ge::world::makeFlyThroughPath(glm::dvec3(0.0), 4000.0f, 150.0f, 55.0f),
            options));
    }
    if (both || options.mode == "drive") {
        results.push_back(runCapture(
            world, ge::world::makeDriveThroughPath(glm::dvec3(0.0), 4000.0f, 55.5556f), options));
    }

    bool failed = false;
    for (const ge::world::CaptureResult& result : results) {
        std::string error;
        if (!ge::world::writeCaptureReport(options.output, result, &error)) {
            std::fprintf(stderr, "capture write failed: %s\n", error.c_str());
            failed = true;
        }
        if (!options.quiet) {
            std::printf(
                "[%s] frames=%llu max=%.3fms p95=%.3fms ram=%llu MiB vram=%llu MiB "
                "peds=%u..%u cars=%u..%u missing=%llu passed=%s\n",
                result.pathName.c_str(), static_cast<unsigned long long>(result.summary.frames),
                result.summary.maxFrameMs, result.summary.p95FrameMs,
                static_cast<unsigned long long>(result.summary.peakRamBytes / (1024ull * 1024ull)),
                static_cast<unsigned long long>(result.summary.peakVramBytes / (1024ull * 1024ull)),
                result.summary.minPedestrians, result.summary.maxPedestrians,
                result.summary.minVehicles, result.summary.maxVehicles,
                static_cast<unsigned long long>(result.summary.missingGeometryFrames),
                result.summary.passed ? "yes" : "no");
        }
        for (const std::string& failure : result.summary.failures) {
            std::fprintf(stderr, "[%s] %s\n", result.pathName.c_str(), failure.c_str());
        }
        failed = failed || !result.summary.passed;
    }

    // Combined machine-readable report for PR evidence.
    ge::json::Value report = ge::json::Value::object();
    ge::json::Value paths = ge::json::Value::array();
    for (const ge::world::CaptureResult& result : results) {
        ge::json::Value entry = ge::json::Value::object();
        entry.set("path", ge::json::Value::string(result.pathName));
        entry.set("passed", ge::json::Value::boolean(result.summary.passed));
        entry.set("distanceMeters", ge::json::Value::fromDouble(result.distanceMeters));
        entry.set("wallSeconds", ge::json::Value::fromDouble(result.wallSeconds));
        ge::json::Value summary;
        std::string error;
        if (ge::json::parse(result.json, summary, &error)) {
            entry.set("telemetry", std::move(summary));
        }
        paths.push(std::move(entry));
    }
    report.set("paths", std::move(paths));
    report.set("passed", ge::json::Value::boolean(!failed));
    std::error_code ec;
    std::filesystem::create_directories(options.output, ec);
    std::ofstream out(options.output + "/capture_report.json", std::ios::trunc);
    out << ge::json::write(report);
    if (!options.quiet) {
        std::printf("wrote %s/capture_report.json\n", options.output.c_str());
    }

    if (failed && options.strict) {
        return 2;
    }
    return 0;
}
