// engine/include/ecs/command_buffer.h
// ECS v2 (M2-05): an explicit record of structural changes, applied later.
//
// Views and parallel systems must not change which entities or components
// exist while they iterate. They record the changes here instead, and the
// owner plays the buffer back at a safe point:
//
//   CommandBuffer commands;
//   ecs.view<Health>().each([&](Entity e, Health& h) {
//       if (h.value <= 0) commands.destroy(e);
//   });
//   commands.playback(ecs);
//
// Commands apply in the order they were recorded. A buffer belongs to one
// thread at a time; give each parallel system its own (SystemScheduler does).
#pragma once

#include "ecs/ECSManager.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <tuple>
#include <utility>
#include <vector>

namespace ge
{

class CommandBuffer
{
public:
    // An entity this buffer will create at playback. Valid only with the
    // buffer that returned it, until that buffer's next playback.
    struct Pending {
        std::uint32_t id = 0;
    };

    CommandBuffer() = default;
    ~CommandBuffer() = default;
    CommandBuffer(CommandBuffer&&) noexcept = default;
    CommandBuffer& operator=(CommandBuffer&&) noexcept = default;
    CommandBuffer(const CommandBuffer&) = delete;
    CommandBuffer& operator=(const CommandBuffer&) = delete;

    Pending create()
    {
        const Pending pending{m_pendingCount++};
        record([pending](ECSManager& ecs, std::vector<Entity>& created) {
            created[pending.id] = ecs.createEntity();
        });
        return pending;
    }

    void destroy(Entity entity)
    {
        record([entity](ECSManager& ecs, std::vector<Entity>&) { ecs.destroyEntity(entity); });
    }

    // The component is constructed now and moved in at playback. Skipped if
    // the entity has died by then.
    template <typename T, typename... Args>
    void add(Entity entity, Args&&... args)
    {
        record([entity, value = T(std::forward<Args>(args)...)](ECSManager& ecs,
                                                                std::vector<Entity>&) mutable {
            if (ecs.isAlive(entity)) {
                ecs.addComponent<T>(entity, std::move(value));
            }
        });
    }

    template <typename T, typename... Args>
    void add(Pending pending, Args&&... args)
    {
        record([pending, value = T(std::forward<Args>(args)...)](
                   ECSManager& ecs, std::vector<Entity>& created) mutable {
            ecs.addComponent<T>(created[pending.id], std::move(value));
        });
    }

    template <typename T>
    void remove(Entity entity)
    {
        record([entity](ECSManager& ecs, std::vector<Entity>&) { ecs.removeComponent<T>(entity); });
    }

    bool empty() const
    {
        return m_commands.empty();
    }
    std::size_t size() const
    {
        return m_commands.size();
    }

    // Applies every command in order, then clears the buffer. Returns the
    // entities created, indexed by Pending::id. Must not run inside a v1
    // system update pass or while the registry is locked.
    std::vector<Entity> playback(ECSManager& ecs)
    {
        std::vector<Entity> created(m_pendingCount);
        std::vector<std::unique_ptr<Command>> commands;
        commands.swap(m_commands);
        m_pendingCount = 0;
        for (auto& command : commands) {
            command->apply(ecs, created);
        }
        return created;
    }

    // Drops every recorded command without applying it.
    void clear()
    {
        m_commands.clear();
        m_pendingCount = 0;
    }

private:
    struct Command {
        Command() = default;
        Command(const Command&) = default;
        Command& operator=(const Command&) = default;
        Command(Command&&) = default;
        Command& operator=(Command&&) = default;
        virtual ~Command() = default;
        virtual void apply(ECSManager& ecs, std::vector<Entity>& created) = 0;
    };

    template <typename Fn>
    struct Model final : Command {
        explicit Model(Fn&& fn) : callable(std::move(fn)) {}
        void apply(ECSManager& ecs, std::vector<Entity>& created) override
        {
            callable(ecs, created);
        }
        Fn callable;
    };

    template <typename Fn>
    void record(Fn&& fn)
    {
        m_commands.push_back(std::make_unique<Model<std::decay_t<Fn>>>(std::forward<Fn>(fn)));
    }

    std::vector<std::unique_ptr<Command>> m_commands;
    std::uint32_t m_pendingCount = 0;
};

} // namespace ge
