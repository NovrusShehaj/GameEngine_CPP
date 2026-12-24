// engine/include/ecs/component_pool.h
// Component storage: unique-owned, type-erased pools.
//
// Layout is a dense component array with parallel entity and generation
// arrays, plus a sparse index from entity slot to dense slot. Removal is
// swap-and-pop and updates exactly one sparse entry (M1-06); insertion is
// exception-safe and leaves the pool unchanged if the component constructor
// throws (M1-05).
//
// Mutation guarantees (documented contract):
//  - References returned by emplace()/find() are invalidated by insertion of
//    the same component type on any entity (dense vector growth) and by
//    removeElement() on that entity (swap-and-pop).
//  - Structural edits during System::update are deferred by ECSManager and
//    applied after the current update pass completes.
#pragma once

#include "ecs/Entity.h"

#include <cstddef>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ge
{

class IComponentPool
{
public:
    virtual ~IComponentPool() = default;

    virtual void removeElement(EntityIndex index) = 0;
    virtual bool hasElement(EntityIndex index, EntityGeneration generation) const = 0;
    virtual std::size_t size() const = 0;
};

template <typename T>
class ComponentPool final : public IComponentPool
{
public:
    template <typename... Args>
    T& emplace(EntityIndex index, EntityGeneration generation, Args&&... args)
    {
        if (auto it = m_lookup.find(index); it != m_lookup.end()) {
            // Replace in place. Construction happens first so a throwing
            // constructor leaves the existing element intact.
            T replacement(std::forward<Args>(args)...);
            m_components[it->second] = std::move(replacement);
            m_generations[it->second] = generation;
            return m_components[it->second];
        }

        // Construct first, then record the slot. If construction throws, no
        // array grows and no lookup entry is written (M1-05). If recording runs
        // out of memory, every container that already grew is rolled back, so
        // the parallel arrays never disagree in length.
        m_components.emplace_back(std::forward<Args>(args)...);
        const std::size_t slot = m_components.size() - 1;
        std::size_t recorded = 0;
        try {
            m_slots.push_back(index);
            recorded = 1;
            m_generations.emplace_back(generation);
            recorded = 2;
            m_lookup.emplace(index, slot);
        } catch (...) {
            if (recorded >= 2) {
                m_generations.pop_back();
            }
            if (recorded >= 1) {
                m_slots.pop_back();
            }
            m_components.pop_back();
            throw;
        }
        return m_components[slot];
    }

    T* find(EntityIndex index, EntityGeneration generation)
    {
        auto it = m_lookup.find(index);
        if (it == m_lookup.end() || m_generations[it->second] != generation) {
            return nullptr;
        }
        return &m_components[it->second];
    }

    const T* find(EntityIndex index, EntityGeneration generation) const
    {
        auto it = m_lookup.find(index);
        if (it == m_lookup.end() || m_generations[it->second] != generation) {
            return nullptr;
        }
        return &m_components[it->second];
    }

    void removeElement(EntityIndex index) override
    {
        auto it = m_lookup.find(index);
        if (it == m_lookup.end()) {
            return;
        }

        const std::size_t slot = it->second;
        const std::size_t last = m_components.size() - 1;
        if (slot != last) {
            // Move the last element into the hole. Its entity index is read
            // from the dense slot array, so one lookup update is enough; the
            // previous implementation scanned the whole map here (M1-06).
            m_components[slot] = std::move(m_components[last]);
            m_slots[slot] = m_slots[last];
            m_generations[slot] = m_generations[last];
            m_lookup[m_slots[slot]] = slot;
        }

        m_components.pop_back();
        m_slots.pop_back();
        m_generations.pop_back();
        m_lookup.erase(it);
    }

    bool hasElement(EntityIndex index, EntityGeneration generation) const override
    {
        auto it = m_lookup.find(index);
        return it != m_lookup.end() && m_generations[it->second] == generation;
    }

    std::size_t size() const override
    {
        return m_components.size();
    }

    // Entity slot stored at a dense index. Exposed so ECSManager can iterate a
    // pool without a lookup round-trip (M2-05 builds views on top of this).
    EntityIndex entityAt(std::size_t slot) const
    {
        return m_slots[slot];
    }

    // Dense component access without a sparse lookup.
    T& at(std::size_t slot)
    {
        return m_components[slot];
    }
    const T& at(std::size_t slot) const
    {
        return m_components[slot];
    }
    EntityGeneration generationAt(std::size_t slot) const
    {
        return m_generations[slot];
    }

private:
    std::vector<T> m_components;
    std::vector<EntityIndex> m_slots;
    std::vector<EntityGeneration> m_generations;
    std::unordered_map<EntityIndex, std::size_t> m_lookup;
};

} // namespace ge
