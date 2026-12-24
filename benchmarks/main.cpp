// benchmarks/main.cpp
// ge_bench (M2-10): the engine's benchmark suite, and the measurement behind
// the M2 exit gates.
//
//   ge_bench [--json FILE] [--repeat N] [--quick] [--gates]
//
// Each benchmark reports the best of --repeat runs in milliseconds. --quick
// shrinks the iteration/job workloads 10x for a smoke run (timings are then
// not comparable). The 100k-entity allocation gate always runs at full size.
// --gates exits 2 unless the M2 gates hold on this machine:
//   * 1,000,000 entities x 3 components iterate in under 5 ms, single-threaded
//   * creating and destroying 100,000 entities per frame performs no heap
//     allocation after warm-up (counted by replacing operator new here)
// scripts/check_benchmarks.py compares two JSON reports for regressions.
#include "core/job_system.h"
#include "ecs/ECSManager.h"
#include "ecs/command_buffer.h"
#include "ecs/scheduler.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <new>
#include <string>
#include <vector>

#ifdef _WIN32
#include <malloc.h>
#endif

namespace
{
std::atomic<std::uint64_t> g_allocations{0};
}

// Counting allocator for this program only: every operator new lands here.
// These replacement operators must allocate raw storage without recursing.
// NOLINTBEGIN(cppcoreguidelines-owning-memory)
void* operator new(std::size_t size)
{
    g_allocations.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(size != 0 ? size : 1)) {
        return p;
    }
    throw std::bad_alloc();
}
void* operator new[](std::size_t size)
{
    return ::operator new(size);
}
void operator delete(void* p) noexcept
{
    std::free(p);
}
void operator delete[](void* p) noexcept
{
    std::free(p);
}
void operator delete(void* p, std::size_t) noexcept
{
    std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept
{
    std::free(p);
}

void* operator new(std::size_t size, std::align_val_t alignment)
{
    const auto align = static_cast<std::size_t>(alignment);
    const std::size_t bytes = size != 0 ? size : 1;
    if (bytes > static_cast<std::size_t>(-1) - (align - 1)) {
        throw std::bad_alloc();
    }
    g_allocations.fetch_add(1, std::memory_order_relaxed);
#ifdef _WIN32
    void* p = _aligned_malloc(bytes, align);
#else
    void* p = std::aligned_alloc(align, (bytes + align - 1) / align * align);
#endif
    if (p != nullptr) {
        return p;
    }
    throw std::bad_alloc();
}
void* operator new[](std::size_t size, std::align_val_t alignment)
{
    return ::operator new(size, alignment);
}
void operator delete(void* p, std::align_val_t) noexcept
{
#ifdef _WIN32
    _aligned_free(p);
#else
    std::free(p);
#endif
}
void operator delete[](void* p, std::align_val_t alignment) noexcept
{
    ::operator delete(p, alignment);
}
void operator delete(void* p, std::size_t, std::align_val_t alignment) noexcept
{
    ::operator delete(p, alignment);
}
void operator delete[](void* p, std::size_t, std::align_val_t alignment) noexcept
{
    ::operator delete(p, alignment);
}
// NOLINTEND(cppcoreguidelines-owning-memory)

namespace
{

struct Position {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};
struct Velocity {
    float x = 1.0f, y = 2.0f, z = 3.0f;
};
struct Mass {
    float value = 1.0f;
};

struct Result {
    std::string name;
    double ms = 0.0;
    std::uint64_t allocations = 0; // maximum across every repetition
    double checksum = 0.0;
};

double milliseconds(const std::function<void()>& body)
{
    const auto start = std::chrono::steady_clock::now();
    body();
    const std::chrono::duration<double, std::milli> elapsed =
        std::chrono::steady_clock::now() - start;
    return elapsed.count();
}

// Best of `repeat` runs of `timed`; `setup` runs before each, untimed.
Result measure(const std::string& name, int repeat, const std::function<void()>& setup,
               const std::function<double()>& timed)
{
    Result result;
    result.name = name;
    result.ms = 1e300;
    for (int i = 0; i < repeat; ++i) {
        if (setup) {
            setup();
        }
        const std::uint64_t before = g_allocations.load();
        double checksum = 0.0;
        const double ms = milliseconds([&] { checksum = timed(); });
        const std::uint64_t allocations = g_allocations.load() - before;
        result.allocations = std::max(result.allocations, allocations);
        if (ms < result.ms) {
            result.ms = ms;
            result.checksum = checksum;
        }
    }
    std::printf("%-34s %10.3f ms  %8llu allocs  checksum %.3f\n", name.c_str(), result.ms,
                static_cast<unsigned long long>(result.allocations), result.checksum);
    std::fflush(stdout);
    return result;
}

} // namespace

int main(int argc, char** argv)
{
    std::string jsonPath;
    int repeat = 7;
    bool quick = false;
    bool gates = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--json") == 0 && i + 1 < argc) {
            jsonPath = argv[++i];
        } else if (std::strcmp(argv[i], "--repeat") == 0 && i + 1 < argc) {
            const char* text = argv[++i];
            const char* end = text + std::strlen(text);
            const auto parsed = std::from_chars(text, end, repeat);
            if (parsed.ec != std::errc{} || parsed.ptr != end || repeat < 1) {
                std::fprintf(stderr, "--repeat needs a positive integer\n");
                return 1;
            }
        } else if (std::strcmp(argv[i], "--quick") == 0) {
            quick = true;
        } else if (std::strcmp(argv[i], "--gates") == 0) {
            gates = true;
        } else {
            std::fprintf(stderr,
                         "usage: ge_bench [--json FILE] [--repeat N] [--quick] [--gates]\n");
            return 1;
        }
    }
    const std::size_t scale = quick ? 10 : 1;
    const std::size_t million = 1000000 / scale;
    // Always exercise the full allocation gate, including in smoke runs.
    const std::size_t churn = 100000;
    std::vector<Result> results;

    // --- ECS: iterate 1M entities x 3 components, single-threaded ----------
    {
        ge::ECSManager ecs;
        for (std::size_t i = 0; i < million; ++i) {
            const ge::Entity e = ecs.createEntity();
            ecs.addComponent<Position>(e);
            ecs.addComponent<Velocity>(e);
            ecs.addComponent<Mass>(e);
        }
        results.push_back(measure("ecs_iterate_1m_x3", repeat, nullptr, [&] {
            double sum = 0.0;
            ecs.view<Position, const Velocity, const Mass>().each(
                [&](Position& p, const Velocity& v, const Mass& m) {
                    p.x += v.x * m.value;
                    p.y += v.y * m.value;
                    p.z += v.z * m.value;
                    sum += static_cast<double>(p.x);
                });
            return sum;
        }));

        // The same world where only 1 in 8 entities has every component.
        ge::ECSManager sparse;
        for (std::size_t i = 0; i < million; ++i) {
            const ge::Entity e = sparse.createEntity();
            sparse.addComponent<Position>(e);
            if (i % 2 == 0) {
                sparse.addComponent<Velocity>(e);
            }
            if (i % 8 == 0) {
                sparse.addComponent<Mass>(e);
            }
        }
        results.push_back(measure("ecs_iterate_1m_sparse_match", repeat, nullptr, [&] {
            double sum = 0.0;
            sparse.view<Position, const Velocity, const Mass>().each(
                [&](Position& p, const Velocity& v, const Mass& m) {
                    p.x += v.x * m.value;
                    sum += static_cast<double>(p.x);
                });
            return sum;
        }));

        // The same three systems through the scheduler on 3 workers.
        ge::JobSystem jobs(3);
        ge::SystemScheduler scheduler;
        scheduler.add("x", ge::SystemAccess().write<Position>().read<Velocity>(),
                      [](ge::ECSManager& w, ge::CommandBuffer&, float dt) {
                          w.view<Position, const Velocity>().each(
                              [dt](Position& p, const Velocity& v) { p.x += v.x * dt; });
                      });
        scheduler.add("mass", ge::SystemAccess().write<Mass>(),
                      [](ge::ECSManager& w, ge::CommandBuffer&, float dt) {
                          w.view<Mass>().each([dt](Mass& m) { m.value += dt * 0.0f; });
                      });
        results.push_back(measure("ecs_scheduler_2_parallel_systems", repeat, nullptr, [&] {
            scheduler.run(ecs, &jobs, 0.016f);
            return 0.0;
        }));
    }

    // --- ECS: create and destroy 100k entities per frame --------------------
    {
        ge::ECSManager ecs;
        std::vector<ge::Entity> frame;
        frame.reserve(churn);
        const auto oneFrame = [&] {
            for (std::size_t i = 0; i < churn; ++i) {
                const ge::Entity e = ecs.createEntity();
                ecs.addComponent<Position>(e);
                ecs.addComponent<Velocity>(e);
                ecs.addComponent<Mass>(e);
                frame.push_back(e);
            }
            for (const ge::Entity e : frame) {
                ecs.destroyEntity(e);
            }
            frame.clear();
        };
        oneFrame(); // warm-up: storage grows to its high-water mark
        oneFrame();
        results.push_back(measure("ecs_create_destroy_100k", repeat, nullptr, [&] {
            oneFrame();
            return static_cast<double>(ecs.entityCount());
        }));
    }

    // --- ECS: command buffer recording and playback --------------------------
    {
        ge::ECSManager ecs;
        std::vector<ge::Entity> entities;
        for (std::size_t i = 0; i < churn; ++i) {
            entities.push_back(ecs.createEntity());
            ecs.addComponent<Position>(entities.back());
        }
        const auto setup = [&] {
            for (const ge::Entity e : entities) {
                ecs.removeComponent<Velocity>(e);
            }
        };
        results.push_back(measure("ecs_command_buffer_100k", repeat, setup, [&] {
            ge::CommandBuffer commands;
            for (const ge::Entity e : entities) {
                commands.add<Velocity>(e);
            }
            commands.playback(ecs);
            return static_cast<double>(ecs.componentCount<Velocity>());
        }));
    }

    // --- Jobs: parallelFor over 4M floats on 3 workers ------------------------
    {
        ge::JobSystem jobs(3);
        std::vector<float> data(4 * million, 1.0f);
        results.push_back(measure("jobs_parallel_for_4m", repeat, nullptr, [&] {
            jobs.parallelFor(data.size(), 16384, [&](std::size_t begin, std::size_t end) {
                for (std::size_t i = begin; i < end; ++i) {
                    data[i] = data[i] * 1.0001f + 0.5f;
                }
            });
            return static_cast<double>(data[0]);
        }));
        std::atomic<int> counter{0};
        results.push_back(measure("jobs_enqueue_10k_tasks", repeat, nullptr, [&] {
            for (std::size_t i = 0; i < 10000 / scale; ++i) {
                jobs.enqueue([&counter] { counter.fetch_add(1, std::memory_order_relaxed); });
            }
            jobs.waitIdle();
            return static_cast<double>(counter.load());
        }));
    }

    // --- Gates and report -----------------------------------------------------
    const Result& iterate = results[0];
    const Result* churnResult = nullptr;
    for (const Result& r : results) {
        if (r.name == "ecs_create_destroy_100k") {
            churnResult = &r;
        }
    }
    const bool iterateGate = !quick && iterate.ms < 5.0;
    const bool allocationGate = churnResult != nullptr && churnResult->allocations == 0;
    std::printf("gate: 1M x 3 iterate < 5 ms single-threaded: %s (%.3f ms)%s\n",
                quick ? "SKIPPED" : (iterateGate ? "PASS" : "FAIL"), iterate.ms,
                quick ? " [--quick: not measured at full size]" : "");
    std::printf("gate: 100k create/destroy per frame, 0 allocations after warm-up: %s (%llu)\n",
                allocationGate ? "PASS" : "FAIL",
                static_cast<unsigned long long>(churnResult ? churnResult->allocations : 0));

    if (!jsonPath.empty()) {
        std::ofstream out(jsonPath);
        out << "{\n  \"schema\": 1,\n  \"quick\": " << (quick ? "true" : "false")
            << ",\n  \"repeat\": " << repeat << ",\n  \"gates\": {\"ecs_iterate_1m_x3_under_5ms\": "
            << (iterateGate ? "true" : "false")
            << ", \"ecs_churn_100k_zero_allocations\": " << (allocationGate ? "true" : "false")
            << "},\n  \"benchmarks\": {\n";
        for (std::size_t i = 0; i < results.size(); ++i) {
            char line[256];
            std::snprintf(line, sizeof(line),
                          "    \"%s\": {\"ms\": %.9f, \"allocations\": %llu}%s\n",
                          results[i].name.c_str(), results[i].ms,
                          static_cast<unsigned long long>(results[i].allocations),
                          i + 1 < results.size() ? "," : "");
            out << line;
        }
        out << "  }\n}\n";
        if (!out) {
            std::fprintf(stderr, "cannot write %s\n", jsonPath.c_str());
            return 1;
        }
    }
    if (gates) {
        // In a --quick run only the allocation gate is meaningful.
        return (allocationGate && (quick || iterateGate)) ? 0 : 2;
    }
    return 0;
}
