// tests/m2_job_tests.cpp
// M2-04: the main-thread queue and task graphs.
#include "core/job_system.h"
#include "testing_framework.h"

#include <atomic>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace ge;

TEST_CASE("M2-04 main-thread tasks run on the calling thread, in order, once")
{
    JobSystem jobs(2);
    const std::thread::id main = std::this_thread::get_id();
    std::vector<int> order;
    std::atomic<int> offMain{0};
    for (int i = 0; i < 50; ++i) {
        jobs.enqueue([&jobs, &order, &offMain, main, i] {
            jobs.enqueueMain([&order, &offMain, main, i] {
                if (std::this_thread::get_id() != main) {
                    offMain.fetch_add(1);
                }
                order.push_back(i);
            });
        });
    }
    jobs.waitIdle();
    CHECK(order.empty()); // nothing runs until the owner asks
    // A task enqueued by a main task waits for the next call.
    jobs.enqueueMain([&jobs, &order] { jobs.enqueueMain([&order] { order.push_back(1000); }); });
    CHECK(jobs.runMainThreadTasks() == 51);
    CHECK(order.size() == 50);
    CHECK(offMain.load() == 0);
    CHECK(jobs.runMainThreadTasks() == 1);
    CHECK(order.back() == 1000);
    CHECK(jobs.runMainThreadTasks() == 0);
}

TEST_CASE("M2-04 task graph runs every task after its dependencies")
{
    for (const std::uint32_t workers : {0u, 1u, 4u}) {
        JobSystem jobs(workers == 0 ? 1 : workers);
        for (int round = 0; round < 50; ++round) {
            TaskGraph graph;
            std::mutex mutex;
            std::vector<int> finished;
            std::vector<std::vector<TaskGraph::TaskId>> deps;
            const auto addTask = [&](std::vector<TaskGraph::TaskId> d) {
                const int index = static_cast<int>(deps.size());
                deps.push_back(d);
                return graph.add(
                    [&mutex, &finished, index] {
                        const std::lock_guard<std::mutex> lock(mutex);
                        finished.push_back(index);
                    },
                    std::move(d));
            };
            // A diamond, a chain and an independent task.
            const auto a = addTask({});
            const auto b = addTask({a});
            const auto c = addTask({a});
            const auto d = addTask({b, c});
            const auto e = addTask({d});
            addTask({});
            addTask({e, a});
            graph.run(workers == 0 ? nullptr : &jobs);

            REQUIRE(finished.size() == deps.size());
            std::vector<int> position(deps.size(), -1);
            for (std::size_t i = 0; i < finished.size(); ++i) {
                position[static_cast<std::size_t>(finished[i])] = static_cast<int>(i);
            }
            bool ordered = true;
            for (std::size_t task = 0; task < deps.size(); ++task) {
                for (const TaskGraph::TaskId dependency : deps[task]) {
                    ordered = ordered && position[dependency] < position[task];
                }
            }
            CHECK(ordered);
        }
    }
}

TEST_CASE("M2-04 task graph rejects forward dependencies and rethrows a task's exception")
{
    TaskGraph bad;
    bool rejected = false;
    try {
        bad.add([] {}, {0}); // task 0 depending on itself
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    CHECK(rejected);
    CHECK(bad.size() == 0);

    JobSystem jobs(3);
    TaskGraph graph;
    std::atomic<int> ranAfter{0};
    const auto first = graph.add([] { throw std::runtime_error("task failed"); });
    graph.add([&ranAfter] { ranAfter.fetch_add(1); }, {first});
    bool threw = false;
    try {
        graph.run(&jobs);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(ranAfter.load() == 0); // its dependent was skipped
}

TEST_CASE("M2-04 task graphs can run inside a pool task with one worker")
{
    JobSystem jobs(1);
    std::atomic<int> result{0};
    jobs.enqueue([&] {
        TaskGraph graph;
        const auto first = graph.add([&] { result.fetch_add(1); });
        graph.add([&] { result.fetch_add(2); }, {first});
        graph.run(&jobs);
    });
    jobs.waitIdle();
    CHECK(result.load() == 3);
}

TEST_CASE("M2-04 nested parallel loops and concurrent dispatches finish every chunk once")
{
    JobSystem jobs(3);
    std::atomic<int> visits{0};
    const auto dispatch = [&] {
        for (int round = 0; round < 100; ++round) {
            jobs.parallelFor(31, 3, [&](std::size_t begin, std::size_t end) {
                jobs.parallelFor(end - begin, 1, [&](std::size_t b, std::size_t e) {
                    visits.fetch_add(static_cast<int>(e - b));
                });
            });
        }
    };
    std::thread caller(dispatch);
    dispatch();
    caller.join();
    CHECK(visits.load() == 6200);
}

TEST_CASE("M2-04 parallel loop exceptions reach the caller and the pool remains usable")
{
    JobSystem jobs(3);
    bool threw = false;
    try {
        jobs.parallelFor(100, 1, [](std::size_t, std::size_t) {
            throw std::runtime_error("parallel failure");
        });
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
    std::atomic<int> visits{0};
    jobs.parallelFor(100, 1, [&](std::size_t begin, std::size_t end) {
        visits.fetch_add(static_cast<int>(end - begin));
    });
    CHECK(visits.load() == 100);
    jobs.waitIdle();
    CHECK(jobs.pendingTaskCount() == 0);
}
