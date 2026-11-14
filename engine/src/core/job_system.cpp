// engine/src/core/job_system.cpp
// M3-08 & M4-03 Parallel-for and async task job system implementation.
#include "core/job_system.h"

#include <algorithm>
#include <utility>

namespace ge
{

JobSystem::JobSystem(std::uint32_t workerCount)
{
    if (workerCount == 0) {
        const unsigned int hw = std::thread::hardware_concurrency();
        workerCount = (hw > 1u) ? (hw - 1u) : 1u;
    }
    m_workers.reserve(workerCount);
    for (std::uint32_t i = 0; i < workerCount; ++i) {
        m_workers.emplace_back([this] { workerLoop(); });
    }
}

JobSystem::~JobSystem()
{
    waitIdle();
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_shutdown = true;
    }
    m_wakeWorkers.notify_all();
    for (std::thread& t : m_workers) {
        if (t.joinable()) {
            t.join();
        }
    }
}

void JobSystem::parallelFor(std::size_t itemCount, std::size_t minGrainSize,
                            const std::function<void(std::size_t begin, std::size_t end)>& body)
{
    if (itemCount == 0 || !body) {
        return;
    }
    const std::size_t grain = std::max<std::size_t>(1, minGrainSize);
    if (itemCount <= grain || m_workers.empty()) {
        body(0, itemCount);
        return;
    }

    // Serialize top-level parallelFor dispatches so multiple callers stay safe.
    std::lock_guard<std::mutex> dispatchLock(m_dispatchMutex);

    const std::size_t totalChunks = (itemCount + grain - 1u) / grain;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_itemCount = itemCount;
        m_grainSize = grain;
        m_nextIndex.store(0, std::memory_order_relaxed);
        m_activeChunks.store(totalChunks, std::memory_order_release);
        m_currentBody = &body;
        ++m_batchGeneration;
    }
    m_wakeWorkers.notify_all();

    // Calling thread helps steal chunks so progress never stalls.
    for (;;) {
        const std::size_t start = m_nextIndex.fetch_add(grain, std::memory_order_relaxed);
        if (start >= itemCount) {
            break;
        }
        const std::size_t end = std::min(itemCount, start + grain);
        body(start, end);
        if (m_activeChunks.fetch_sub(1, std::memory_order_acq_rel) == 1u) {
            std::lock_guard<std::mutex> lock(m_stateMutex);
            m_doneCv.notify_all();
            break;
        }
    }

    std::unique_lock<std::mutex> lock(m_stateMutex);
    m_doneCv.wait(lock, [this] { return m_activeChunks.load(std::memory_order_acquire) == 0u; });
    m_currentBody = nullptr;
}

void JobSystem::enqueue(std::function<void()> task)
{
    if (!task) {
        return;
    }
    if (m_workers.empty()) {
        task();
        return;
    }
    m_inFlightTasks.fetch_add(1, std::memory_order_acq_rel);
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_taskQueue.push_back(std::move(task));
    }
    m_wakeWorkers.notify_one();
}

void JobSystem::waitIdle()
{
    std::unique_lock<std::mutex> lock(m_stateMutex);
    m_idleCv.wait(lock, [this] {
        return m_taskQueue.empty() && m_inFlightTasks.load(std::memory_order_acquire) == 0u;
    });
}

void JobSystem::workerLoop()
{
    std::uint64_t seenGen = 0;
    for (;;) {
        const std::function<void(std::size_t, std::size_t)>* batchFn = nullptr;
        std::size_t count = 0;
        std::size_t grain = 1;
        std::function<void()> asyncTask;

        {
            std::unique_lock<std::mutex> lock(m_stateMutex);
            m_wakeWorkers.wait(lock, [this, &seenGen] {
                return m_shutdown || (m_batchGeneration != seenGen && m_currentBody != nullptr) ||
                       !m_taskQueue.empty();
            });
            if (m_shutdown && m_taskQueue.empty()) {
                return;
            }
            if (m_batchGeneration != seenGen && m_currentBody != nullptr) {
                seenGen = m_batchGeneration;
                batchFn = m_currentBody;
                count = m_itemCount;
                grain = m_grainSize;
            } else if (!m_taskQueue.empty()) {
                asyncTask = std::move(m_taskQueue.front());
                m_taskQueue.pop_front();
            }
        }

        if (batchFn != nullptr) {
            for (;;) {
                const std::size_t start = m_nextIndex.fetch_add(grain, std::memory_order_relaxed);
                if (start >= count) {
                    break;
                }
                const std::size_t end = std::min(count, start + grain);
                (*batchFn)(start, end);
                if (m_activeChunks.fetch_sub(1, std::memory_order_acq_rel) == 1u) {
                    std::lock_guard<std::mutex> lock(m_stateMutex);
                    m_doneCv.notify_all();
                    break;
                }
            }
        } else if (asyncTask) {
            asyncTask();
            if (m_inFlightTasks.fetch_sub(1, std::memory_order_acq_rel) == 1u) {
                std::lock_guard<std::mutex> lock(m_stateMutex);
                if (m_taskQueue.empty()) {
                    m_idleCv.notify_all();
                }
            }
        }
    }
}

} // namespace ge
