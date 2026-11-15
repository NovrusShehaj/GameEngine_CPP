// engine/include/core/job_system.h
// Thread-pool job system supporting both chunked `parallelFor` dispatches and
// asynchronous background task queues (`enqueue` / `waitIdle`) for CPU-parallel
// culling (M3-08) and async runtime asset loading (M4-03).
//
// Invariant: pure C++20 `core` module; zero GLFW or OpenGL dependencies so
// headless builds and CPU tests exercise the exact same parallel scheduler.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace ge
{

class JobSystem
{
public:
    // `workerCount == 0` picks `max(1, hardware_concurrency - 1)` background threads.
    explicit JobSystem(std::uint32_t workerCount = 0);
    ~JobSystem();

    JobSystem(const JobSystem&) = delete;
    JobSystem& operator=(const JobSystem&) = delete;
    JobSystem(JobSystem&&) = delete;
    JobSystem& operator=(JobSystem&&) = delete;

    std::uint32_t workerCount() const noexcept
    {
        return static_cast<std::uint32_t>(m_workers.size());
    }

    // Splits `[0, itemCount)` into chunks of at least `minGrainSize` and executes
    // `body(begin, end)` across worker threads plus the calling thread, blocking
    // until all chunks complete.
    void parallelFor(std::size_t itemCount, std::size_t minGrainSize,
                     const std::function<void(std::size_t begin, std::size_t end)>& body);

    // Enqueues an asynchronous background job executed on a worker thread (M4-03).
    void enqueue(std::function<void()> task);

    // Blocks until all enqueued async jobs currently in flight or queued have completed.
    void waitIdle();

    std::size_t pendingTaskCount() const noexcept
    {
        return m_inFlightTasks.load(std::memory_order_acquire);
    }

    // Main-thread queue (M2-04): work that must run on the thread that owns
    // the window and GL context. Any thread may enqueue; the owning thread
    // calls runMainThreadTasks() once per frame. Tasks run in FIFO order;
    // tasks enqueued while it runs wait for the next call. Returns how many ran.
    void enqueueMain(std::function<void()> task);
    std::size_t runMainThreadTasks();

private:
    void workerLoop();

    std::vector<std::thread> m_workers;
    std::mutex m_dispatchMutex;
    std::mutex m_stateMutex;
    std::condition_variable m_wakeWorkers;
    std::condition_variable m_doneCv;
    std::condition_variable m_idleCv;

    bool m_shutdown = false;
    std::uint64_t m_batchGeneration = 0;
    std::size_t m_itemCount = 0;
    std::size_t m_grainSize = 64;
    std::atomic<std::size_t> m_nextIndex{0};
    std::atomic<std::size_t> m_activeChunks{0};
    const std::function<void(std::size_t, std::size_t)>* m_currentBody = nullptr;

    std::deque<std::function<void()>> m_taskQueue;
    std::atomic<std::size_t> m_inFlightTasks{0};

    std::mutex m_mainMutex;
    std::vector<std::function<void()>> m_mainQueue;
};

// A set of tasks with dependencies (M2-04). A task runs only after every task
// it depends on has finished; tasks with no path between them may run at the
// same time. Dependencies must name tasks added earlier, so a graph cannot
// contain a cycle.
//
//   TaskGraph graph;
//   const auto cull = graph.add([&] { ... });
//   const auto anim = graph.add([&] { ... });
//   graph.add([&] { ... }, {cull, anim}); // after both
//   graph.run(&jobs);
class TaskGraph
{
public:
    using TaskId = std::size_t;

    // Throws std::invalid_argument if a dependency is not an earlier task.
    TaskId add(std::function<void()> task, std::vector<TaskId> dependencies = {});

    // Runs every task and blocks until all have finished. The calling thread
    // runs tasks too. With `jobs` null or without workers, tasks run here in
    // the order they were added. If a task throws, tasks not yet started are
    // skipped and the first exception is rethrown. A graph can be run again.
    void run(JobSystem* jobs);

    std::size_t size() const noexcept
    {
        return m_tasks.size();
    }

private:
    struct Task {
        std::function<void()> fn;
        std::vector<TaskId> dependencies;
        std::vector<TaskId> dependents;
    };
    std::vector<Task> m_tasks;
};

} // namespace ge
