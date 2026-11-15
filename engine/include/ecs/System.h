// engine/include/ecs/System.h
// System (PR-05): systems declare which component combination they care about
// via a component signature; the manager keeps system membership in sync with
// component changes. Systems are owned exclusively by ECSManager (unique_ptr).
//
// These are the v1 "member set" systems, kept for existing code. New code
// iterates with ECSManager::view<...>() and schedules with SystemScheduler
// (ecs/scheduler.h), which runs systems in parallel from declared access sets.
#pragma once

#include "ecs/Component.h"
#include "ecs/Entity.h"

#include <algorithm>
#include <cstdint>
#include <set>
#include <vector>

namespace ge
{

// A set of component types, of any size (ECS v2: no 64-type limit).
class Signature
{
public:
    void set(ComponentTypeId id)
    {
        const auto it = std::lower_bound(m_types.begin(), m_types.end(), id);
        if (it == m_types.end() || *it != id) {
            m_types.insert(it, id);
        }
    }
    bool test(ComponentTypeId id) const
    {
        return std::binary_search(m_types.begin(), m_types.end(), id);
    }
    // Sorted, unique component type ids.
    const std::vector<ComponentTypeId>& types() const
    {
        return m_types;
    }
    bool empty() const
    {
        return m_types.empty();
    }
    friend bool operator==(const Signature& a, const Signature& b)
    {
        return a.m_types == b.m_types;
    }

private:
    std::vector<ComponentTypeId> m_types;
};

class System
{
public:
    System() = default;
    System(const System&) = default;
    System& operator=(const System&) = default;
    System(System&&) = default;
    System& operator=(System&&) = default;
    virtual ~System() = default;

    // Called for each entity whose signature matches this system's signature
    // during ECSManager::updateSystems. Structural edits requested during
    // update are deferred until the pass completes.
    virtual void update(float deltaTime, const std::set<Entity>& entities) = 0;

    const Signature& signature() const
    {
        return m_signature;
    }

private:
    friend class ECSManager;

    Signature m_signature;
};

} // namespace ge
