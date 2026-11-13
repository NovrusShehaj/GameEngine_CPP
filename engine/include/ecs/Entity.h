// engine/include/ecs/Entity.h
// Entity (PR-05): a lightweight value handle into one ECSManager. It carries
// the slot index, the generation at creation time, and the owning registry so
// stale or cross-registry handles are rejected deterministically instead of
// silently aliasing another entity.
#pragma once

#include <cstdint>

namespace ge
{

class ECSManager;

using EntityIndex = std::uint32_t;
using EntityGeneration = std::uint32_t;

inline constexpr EntityIndex kInvalidEntityIndex = 0xFFFFFFFFu;

class Entity
{
public:
    Entity() = default;

    // Only ECSManager creates live entities; the constructor is public to keep
    // Entity a trivially copyable value type for storage in systems/tests.
    Entity(const ECSManager* registry, EntityIndex index, EntityGeneration generation)
        : m_registry(registry), m_index(index), m_generation(generation)
    {
    }

    bool isValid() const
    {
        return m_registry != nullptr && m_index != kInvalidEntityIndex;
    }

    const ECSManager* registry() const
    {
        return m_registry;
    }
    EntityIndex index() const
    {
        return m_index;
    }
    EntityGeneration generation() const
    {
        return m_generation;
    }

    // Value semantics: entities compare by registry, index and generation.
    friend bool operator==(const Entity& a, const Entity& b)
    {
        return a.m_registry == b.m_registry && a.m_index == b.m_index &&
               a.m_generation == b.m_generation;
    }
    friend bool operator!=(const Entity& a, const Entity& b)
    {
        return !(a == b);
    }
    // Strict weak ordering so systems can keep ordered entity containers.
    friend bool operator<(const Entity& a, const Entity& b)
    {
        if (a.m_registry != b.m_registry) {
            return a.m_registry < b.m_registry;
        }
        if (a.m_index != b.m_index) {
            return a.m_index < b.m_index;
        }
        return a.m_generation < b.m_generation;
    }

private:
    const ECSManager* m_registry = nullptr;
    EntityIndex m_index = kInvalidEntityIndex;
    EntityGeneration m_generation = 0;
};

} // namespace ge
