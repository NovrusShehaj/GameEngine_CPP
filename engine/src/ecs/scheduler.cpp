// engine/src/ecs/scheduler.cpp
#include "ecs/scheduler.h"

#include "core/job_system.h"

#include <algorithm>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <utility>

namespace ge
{

namespace
{
bool overlaps(const Signature& a, const Signature& b)
{
    return std::any_of(a.types().begin(), a.types().end(),
                       [&b](ComponentTypeId id) { return b.test(id); });
}
} // namespace

bool SystemAccess::conflictsWith(const SystemAccess& other) const
{
    if (m_exclusive || other.m_exclusive) {
        return true;
    }
    return overlaps(m_writes, other.m_writes) || overlaps(m_writes, other.m_reads) ||
           overlaps(m_reads, other.m_writes);
}

void SystemScheduler::add(std::string name, SystemAccess access, SystemFn fn)
{
    Entry entry;
    entry.name = std::move(name);
    entry.access = std::move(access);
    entry.fn = std::move(fn);
    for (const Entry& earlier : m_systems) {
        if (earlier.access.conflictsWith(entry.access)) {
            entry.stage = std::max(entry.stage, earlier.stage + 1);
        }
    }
    m_stageCount = std::max(m_stageCount, entry.stage + 1);
    m_systems.push_back(std::move(entry));
}

std::vector<std::vector<std::string>> SystemScheduler::stages() const
{
    std::vector<std::vector<std::string>> out(m_stageCount);
    for (const Entry& entry : m_systems) {
        out[entry.stage].push_back(entry.name);
    }
    return out;
}

void SystemScheduler::run(ECSManager& ecs, JobSystem* jobs, float dt)
{
    std::vector<Entry*> stage;
    for (std::size_t index = 0; index < m_stageCount; ++index) {
        stage.clear();
        for (Entry& entry : m_systems) {
            if (entry.stage == index && entry.fn) {
                stage.push_back(&entry);
            }
        }
        if (stage.empty()) {
            continue;
        }

        std::exception_ptr failure;
        std::mutex mutex;
        const auto runOne = [&](Entry& entry) {
            try {
                entry.fn(ecs, entry.commands, dt);
            } catch (...) {
                const std::lock_guard<std::mutex> lock(mutex);
                if (!failure) {
                    failure = std::current_exception();
                }
            }
        };

        ecs.lockStructure(true);
        if (jobs == nullptr || jobs->workerCount() == 0 || stage.size() == 1) {
            for (Entry* entry : stage) {
                runOne(*entry);
            }
        } else {
            // All but the first go to the pool; this thread runs the first,
            // then waits for the rest of this stage only.
            std::condition_variable done;
            std::size_t remaining = stage.size() - 1;
            for (std::size_t i = 1; i < stage.size(); ++i) {
                jobs->enqueue([&, entry = stage[i]] {
                    runOne(*entry);
                    const std::lock_guard<std::mutex> lock(mutex);
                    if (--remaining == 0) {
                        done.notify_one();
                    }
                });
            }
            runOne(*stage[0]);
            std::unique_lock<std::mutex> lock(mutex);
            done.wait(lock, [&remaining] { return remaining == 0; });
        }
        ecs.lockStructure(false);

        if (failure) {
            for (Entry* entry : stage) {
                entry->commands.clear();
            }
            std::rethrow_exception(failure);
        }
        for (Entry* entry : stage) {
            entry->commands.playback(ecs);
        }
    }
}

} // namespace ge
