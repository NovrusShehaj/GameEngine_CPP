// engine/src/core/job_system.cpp
// M3-08 & M4-03 Parallel-for and async task job system implementation.
#include "core/job_system.h"

#include <algorithm>
#include <exception>
#include <stdexcept>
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

void JobSystem::enqueueMain(std::function<void()> task)
{
    if (!task) {
        return;
    }
    const std::lock_guard<std::mutex> lock(m_mainMutex);
    m_mainQueue.push_back(std::move(task));
}

std::size_t JobSystem::runMainThreadTasks()
{
    std::vector<std::function<void()>> batch;
    {
        const std::lock_guard<std::mutex> lock(m_mainMutex);
        batch.swap(m_mainQueue);
    }
    for (std::function<void()>& task : batch) {
        task();
    }
    return batch.size();
}

TaskGraph::TaskId TaskGraph::add(std::function<void()> task, std::vector<TaskId> dependencies)
{
    const TaskId id = m_tasks.size();
    for (const TaskId dependency : dependencies) {
        if (dependency >= id) {
            throw std::invalid_argument("TaskGraph: a dependency must be an earlier task");
        }
    }
    for (const TaskId dependency : dependencies) {
        m_tasks[dependency].dependents.push_back(id);
    }
    Task entry;
    entry.fn = std::move(task);
    entry.dependencies = std::move(dependencies);
    m_tasks.push_back(std::move(entry));
    return id;
}

void TaskGraph::run(JobSystem* jobs)
{
    if (m_tasks.empty()) {
        return;
    }
    if (jobs == nullptr || jobs->workerCount() == 0) {
        // Insertion order is a valid topological order.
        for (Task& task : m_tasks) {
            if (task.fn) {
                task.fn();
            }
        }
        return;
    }

    struct State {
        std::mutex mutex;
        std::condition_variable changed;
        std::vector<std::size_t> unmet;
        std::deque<TaskId> ready; // for the calling thread to help with
        std::size_t finished = 0;
        std::exception_ptr failure;
    } state;
    state.unmet.reserve(m_tasks.size());
    for (const Task& task : m_tasks) {
        state.unmet.push_back(task.dependencies.size());
    }

    // Runs one task, then releases its dependents: each newly ready task is
    // offered to the pool and to the calling thread, whichever takes it first.
    std::function<void(TaskId)> execute;
    std::vector<std::atomic<bool>> claimed(m_tasks.size());
    const auto offer = [&](TaskId id) {
        {
            const std::lock_guard<std::mutex> lock(state.mutex);
            state.ready.push_back(id);
        }
        state.changed.notify_all();
        jobs->enqueue([&execute, id] { execute(id); });
    };
    execute = [&](TaskId id) {
        if (claimed[id].exchange(true, std::memory_order_acq_rel)) {
            return; // the other side took it
        }
        bool skip = false;
        {
            const std::lock_guard<std::mutex> lock(state.mutex);
            skip = static_cast<bool>(state.failure);
        }
        if (!skip && m_tasks[id].fn) {
            try {
                m_tasks[id].fn();
            } catch (...) {
                const std::lock_guard<std::mutex> lock(state.mutex);
                if (!state.failure) {
                    state.failure = std::current_exception();
                }
            }
        }
        std::vector<TaskId> released;
        {
            const std::lock_guard<std::mutex> lock(state.mutex);
            ++state.finished;
            for (const TaskId dependent : m_tasks[id].dependents) {
                if (--state.unmet[dependent] == 0) {
                    released.push_back(dependent);
                }
            }
        }
        state.changed.notify_all();
        for (const TaskId next : released) {
            offer(next);
        }
    };

    for (TaskId id = 0; id < m_tasks.size(); ++id) {
        if (m_tasks[id].dependencies.empty()) {
            offer(id);
        }
    }
    // Help until every task has finished.
    for (;;) {
        TaskId id = 0;
        {
            std::unique_lock<std::mutex> lock(state.mutex);
            state.changed.wait(
                lock, [&] { return state.finished == m_tasks.size() || !state.ready.empty(); });
            if (state.finished == m_tasks.size()) {
                break;
            }
            id = state.ready.front();
            state.ready.pop_front();
        }
        execute(id);
    }
    // Pool tasks that lost the race for a claim still hold references to this
    // frame's state: wait for them to return before leaving.
    jobs->waitIdle();
    if (state.failure) {
        std::rethrow_exception(state.failure);
    }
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
