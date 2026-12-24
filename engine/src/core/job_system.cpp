// engine/src/core/job_system.cpp
// M3-08 & M4-03 Parallel-for and async task job system implementation.
#include "core/job_system.h"
#include "diagnostics/crash_handler.h"

#include <algorithm>
#include <exception>
#include <stdexcept>
#include <utility>

namespace ge
{

namespace
{
// Applies to both worker callbacks and caller-assisted execution. A nested
// dispatch must not wait for a worker that is waiting for its parent.
thread_local bool s_insideJob = false;
struct JobScope {
    bool previous = s_insideJob;
    JobScope(const JobScope&) = delete;
    JobScope& operator=(const JobScope&) = delete;
    JobScope(JobScope&&) = delete;
    JobScope& operator=(JobScope&&) = delete;
    JobScope()
    {
        s_insideJob = true;
    }
    ~JobScope()
    {
        s_insideJob = previous;
    }
};
} // namespace

JobSystem::JobSystem(std::uint32_t workerCount)
{
    if (workerCount == 0) {
        const unsigned int hw = std::thread::hardware_concurrency();
        workerCount = (hw > 1u) ? (hw - 1u) : 1u;
    }
    m_workers.reserve(workerCount);
    try {
        for (std::uint32_t i = 0; i < workerCount; ++i) {
            m_workers.emplace_back([this] { workerLoop(); });
        }
    } catch (...) {
        {
            const std::lock_guard<std::mutex> lock(m_stateMutex);
            m_shutdown = true;
        }
        m_wakeWorkers.notify_all();
        for (std::thread& worker : m_workers) {
            worker.join();
        }
        throw;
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
    if (itemCount <= grain || m_workers.empty() || s_insideJob) {
        const JobScope scope;
        body(0, itemCount);
        return;
    }

    // Each dispatch owns its counters. Workers finishing an earlier dispatch
    // cannot consume indices belonging to a later one.
    const std::size_t totalChunks = 1 + (itemCount - 1) / grain;
    std::atomic<std::size_t> next{0};
    std::atomic<bool> cancelled{false};
    std::mutex mutex;
    std::condition_variable done;
    std::size_t pending = 0;
    std::exception_ptr failure;
    const auto recordFailure = [&] {
        const std::lock_guard<std::mutex> lock(mutex);
        if (!failure) {
            failure = std::current_exception();
        }
        cancelled.store(true, std::memory_order_relaxed);
    };
    const auto work = [&] {
        const JobScope scope;
        try {
            while (!cancelled.load(std::memory_order_relaxed)) {
                const std::size_t chunk = next.fetch_add(1, std::memory_order_relaxed);
                if (chunk >= totalChunks) {
                    break;
                }
                const std::size_t begin = chunk * grain;
                body(begin, begin + std::min(grain, itemCount - begin));
            }
        } catch (...) {
            recordFailure();
        }
    };
    const std::size_t helpers = std::min(m_workers.size(), totalChunks - 1);
    for (std::size_t i = 0; i < helpers; ++i) {
        {
            const std::lock_guard<std::mutex> lock(mutex);
            ++pending;
        }
        try {
            enqueue([&] {
                work();
                const std::lock_guard<std::mutex> lock(mutex);
                --pending;
                done.notify_one();
            });
        } catch (...) {
            recordFailure();
            const std::lock_guard<std::mutex> lock(mutex);
            --pending;
            break;
        }
    }
    work();
    std::unique_lock<std::mutex> lock(mutex);
    done.wait(lock, [&] { return pending == 0; });
    if (failure) {
        std::rethrow_exception(failure);
    }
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
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        m_taskQueue.push_back(std::move(task));
        m_inFlightTasks.fetch_add(1, std::memory_order_acq_rel);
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

    std::vector<std::size_t> unmet;
    std::vector<std::vector<TaskId>> dependents(m_tasks.size());
    std::vector<TaskId> ready;
    unmet.reserve(m_tasks.size());
    for (TaskId id = 0; id < m_tasks.size(); ++id) {
        unmet.push_back(m_tasks[id].dependencies.size());
        if (unmet.back() == 0) {
            ready.push_back(id);
        }
        for (const TaskId dependency : m_tasks[id].dependencies) {
            dependents[dependency].push_back(id);
        }
    }
    // Execute topological waves. Only this graph's work is joined; waiting on
    // pool-wide idle would deadlock if a graph were itself a pool task.
    while (!ready.empty()) {
        jobs->parallelFor(ready.size(), 1, [&](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i) {
                if (m_tasks[ready[i]].fn) {
                    m_tasks[ready[i]].fn();
                }
            }
        });
        std::vector<TaskId> next;
        for (const TaskId id : ready) {
            for (const TaskId dependent : dependents[id]) {
                if (--unmet[dependent] == 0) {
                    next.push_back(dependent);
                }
            }
        }
        ready = std::move(next);
    }
}

void JobSystem::workerLoop()
{
    // A stack overflow in a job is reported like any other crash.
    diagnostics::prepareThreadForCrashReports();
    for (;;) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(m_stateMutex);
            m_wakeWorkers.wait(lock, [this] { return m_shutdown || !m_taskQueue.empty(); });
            if (m_shutdown && m_taskQueue.empty()) {
                return;
            }
            task = std::move(m_taskQueue.front());
            m_taskQueue.pop_front();
        }
        {
            const JobScope scope;
            task();
        }
        {
            const std::lock_guard<std::mutex> lock(m_stateMutex);
            if (m_inFlightTasks.fetch_sub(1, std::memory_order_acq_rel) == 1u) {
                m_idleCv.notify_all();
            }
        }
    }
}

} // namespace ge
