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
#include <memory>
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

private:
    // One parallelFor dispatch. Each dispatch owns its counters, and workers
    // hold it by shared_ptr. A worker still leaving an earlier dispatch can
    // only see that dispatch's exhausted counters, never a later one's. With
    // shared counters, a late worker could claim indices after the next
    // dispatch reset them and run the previous, already-destroyed body.
    struct Batch {
        const std::function<void(std::size_t, std::size_t)>* body = nullptr;
        std::size_t itemCount = 0;
        std::size_t grainSize = 1;
        std::atomic<std::size_t> nextIndex{0};
        std::atomic<std::size_t> remainingChunks{0};
    };

    void workerLoop();
    void runBatch(Batch& batch);

    std::vector<std::thread> m_workers;
    std::mutex m_dispatchMutex;
    std::mutex m_stateMutex;
    std::condition_variable m_wakeWorkers;
    std::condition_variable m_doneCv;
    std::condition_variable m_idleCv;

    bool m_shutdown = false;
    std::uint64_t m_batchGeneration = 0;
    std::shared_ptr<Batch> m_currentBatch;

    std::deque<std::function<void()>> m_taskQueue;
    std::atomic<std::size_t> m_inFlightTasks{0};
};

} // namespace ge
