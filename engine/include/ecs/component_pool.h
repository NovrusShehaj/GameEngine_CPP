// engine/include/ecs/component_pool.h
// Component storage (PR-05): unique-owned, type-erased pools. Each pool stores
// components densely for entities that have them, indexed by entity index,
// with a parallel generations array so stale handles are rejected.
//
// Mutation guarantees (documented contract):
//  - Component references are invalidated by addComponent of the same type on
//    any entity (dense vector reallocation) and by removeComponent on that
//    entity (swap-and-pop).
//  - Structural edits during System::update are deferred: ECSManager queues
//    them and applies them after the current update pass completes.
#pragma once

#include "ecs/Entity.h"

#include <cstddef>
#include <memory>
#include <unordered_map>
#include <vector>

namespace ge {

class IComponentPool {
public:
    virtual ~IComponentPool() = default;

    virtual void removeElement(EntityIndex index) = 0;
    virtual bool hasElement(EntityIndex index, EntityGeneration generation) const = 0;
    virtual std::size_t size() const = 0;
};

// Dense pool: components_[i] belongs to entityIndexOfEntities_[i], whose
// generation was generations_[i] at insertion time.
template <typename T>
class ComponentPool final : public IComponentPool {
public:
    template <typename... Args>
    T& emplace(EntityIndex index, EntityGeneration generation, Args&&... args) {
        auto it = m_lookup.find(index);
        if (it != m_lookup.end()) {
            // Replace in place: destroy and reconstruct.
            m_components[it->second] = T(std::forward<Args>(args)...);
            return m_components[it->second];
        }
        m_lookup.emplace(index, m_components.size());
        m_generations.push_back(generation);
        m_components.emplace_back(std::forward<Args>(args)...);
        return m_components.back();
    }

    T* find(EntityIndex index, EntityGeneration generation) {
        auto it = m_lookup.find(index);
        if (it == m_lookup.end() || m_generations[it->second] != generation) {
            return nullptr;
        }
        return &m_components[it->second];
    }

    const T* find(EntityIndex index, EntityGeneration generation) const {
        auto it = m_lookup.find(index);
        if (it == m_lookup.end() || m_generations[it->second] != generation) {
            return nullptr;
        }
        return &m_components[it->second];
    }

    void removeElement(EntityIndex index) override {
        auto it = m_lookup.find(index);
        if (it == m_lookup.end()) {
            return;
        }
        const std::size_t denseIndex = it->second;
        const std::size_t lastIndex = m_components.size() - 1;
        if (denseIndex != lastIndex) {
            m_components[denseIndex] = std::move(m_components[lastIndex]);
            m_generations[denseIndex] = m_generations[lastIndex];
            // Fix the moved element's lookup entry.
            for (auto& [entityIndex, densePos] : m_lookup) {
                if (densePos == lastIndex) {
                    densePos = denseIndex;
                    break;
                }
            }
        }
        m_components.pop_back();
        m_generations.pop_back();
        m_lookup.erase(it);
    }

    bool hasElement(EntityIndex index, EntityGeneration generation) const override {
        auto it = m_lookup.find(index);
        return it != m_lookup.end() && m_generations[it->second] == generation;
    }

    std::size_t size() const override { return m_components.size(); }

private:
    std::vector<T> m_components;
    std::vector<EntityGeneration> m_generations;
    std::unordered_map<EntityIndex, std::size_t> m_lookup;
};

} // namespace ge
