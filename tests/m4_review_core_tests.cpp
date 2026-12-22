// tests/m4_review_core_tests.cpp
// Regressions found in review of the M3-M4 branch that need no renderer: the
// job system's parallelFor. Runs in headless builds too.
#include "core/job_system.h"
#include "testing_framework.h"

#include <atomic>
#include <cstddef>
#include <vector>

using namespace ge;

TEST_CASE("back-to-back parallelFor dispatches run every index exactly once")
{
    // A worker still leaving one dispatch used to claim indices after the next
    // dispatch reset the shared counters, running the previous (destroyed) body
    // and decrementing the new dispatch's chunk count. Alternating a tiny and a
    // large dispatch across many workers made that window easy to hit.
    JobSystem jobs(8);
    for (int round = 0; round < 3000; ++round) {
        const std::size_t count = (round % 2 == 0) ? 2u : 256u;
        std::vector<std::atomic<int>> hits(count);
        jobs.parallelFor(count, 1, [&hits](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i) {
                hits[i].fetch_add(1, std::memory_order_relaxed);
            }
        });
        for (const std::atomic<int>& hit : hits) {
            if (hit.load(std::memory_order_relaxed) != 1) {
                CHECK(hit.load(std::memory_order_relaxed) == 1);
                return;
            }
        }
    }
}
