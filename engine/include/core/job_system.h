// engine/include/core/job_system.h
// Thread-pool parallel-for dispatcher for CPU-parallel frustum culling, LOD
// selection, and draw-key generation (M3-08).
//
// Invariant: pure C++20 `core` module; zero GLFW or OpenGL dependencies so
// headless builds and CPU tests exercise the exact same parallel scheduler.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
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

private:
    void workerLoop();

    std::vector<std::thread> m_workers;
    std::mutex m_dispatchMutex;
    std::mutex m_stateMutex;
    std::condition_variable m_wakeWorkers;
    std::condition_variable m_doneCv;

    bool m_shutdown = false;
    std::uint64_t m_batchGeneration = 0;
    std::size_t m_itemCount = 0;
    std::size_t m_grainSize = 64;
    std::atomic<std::size_t> m_nextIndex{0};
    std::atomic<std::size_t> m_activeChunks{0};
    const std::function<void(std::size_t, std::size_t)>* m_currentBody = nullptr;
};

} // namespace ge
