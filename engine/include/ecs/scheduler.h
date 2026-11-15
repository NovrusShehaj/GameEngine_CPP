// engine/include/ecs/scheduler.h
// ECS v2 (M2-05): a system scheduler driven by declared read/write sets.
//
// Each system states which component types it reads and which it writes. Two
// systems conflict when one writes a type the other reads or writes. The
// scheduler keeps registration order between conflicting systems and puts
// every system in the earliest stage after the systems it conflicts with, so
// systems in one stage can run at the same time on the job system.
//
//   SystemScheduler scheduler;
//   scheduler.add("integrate", SystemAccess().write<Position>().read<Velocity>(),
//                 [](ECSManager& ecs, CommandBuffer&, float dt) {
//                     ecs.view<Position, const Velocity>().each(...);
//                 });
//   scheduler.run(ecs, &jobs, dt);
//
// While a stage runs, the registry is locked: systems change structure only
// through their CommandBuffer. The buffers are played back after each stage,
// in registration order, so results do not depend on thread timing.
// The declared sets are a contract; the scheduler cannot check that a system
// touches only what it declared.
#pragma once

#include "ecs/ECSManager.h"
#include "ecs/command_buffer.h"

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace ge
{

class JobSystem;

class SystemAccess
{
public:
    template <typename... Ts>
    SystemAccess& read()
    {
        (m_reads.set(ComponentType<Ts>::id()), ...);
        return *this;
    }
    template <typename... Ts>
    SystemAccess& write()
    {
        (m_writes.set(ComponentType<Ts>::id()), ...);
        return *this;
    }
    // Conflicts with every other system: runs alone in its stage. For systems
    // that touch state outside the ECS, or whose access is not known.
    SystemAccess& exclusive()
    {
        m_exclusive = true;
        return *this;
    }

    bool conflictsWith(const SystemAccess& other) const;

private:
    Signature m_reads;
    Signature m_writes;
    bool m_exclusive = false;
};

class SystemScheduler
{
public:
    using SystemFn = std::function<void(ECSManager& ecs, CommandBuffer& commands, float dt)>;

    // Systems keep their registration order wherever they conflict.
    void add(std::string name, SystemAccess access, SystemFn fn);

    // Runs every stage in order. With `jobs` null (or one system in a stage)
    // systems run on the calling thread. An exception from a system is
    // rethrown here after its stage finishes; later stages do not run.
    void run(ECSManager& ecs, JobSystem* jobs, float dt);

    // System names per stage, for tests and diagnostics.
    std::vector<std::vector<std::string>> stages() const;

    std::size_t systemCount() const
    {
        return m_systems.size();
    }

private:
    struct Entry {
        std::string name;
        SystemAccess access;
        SystemFn fn;
        std::size_t stage = 0;
        CommandBuffer commands;
    };

    std::vector<Entry> m_systems;
    std::size_t m_stageCount = 0;
};

} // namespace ge
