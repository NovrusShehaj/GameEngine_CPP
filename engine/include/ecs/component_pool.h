// engine/include/ecs/component_pool.h
// Component storage: unique-owned, type-erased pools.
//
// Layout (ECS v2, M2-05) is a dense component array with parallel entity and
// generation arrays, plus a paged sparse index from entity slot to dense slot:
// pages of kPageSize entries allocated on first use, so memory follows the
// entity ranges in use and a lookup is two array reads, no hashing. Removal is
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

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace ge
{

class IComponentPool
{
public:
    IComponentPool() = default;
    IComponentPool(const IComponentPool&) = default;
    IComponentPool& operator=(const IComponentPool&) = default;
    IComponentPool(IComponentPool&&) = default;
    IComponentPool& operator=(IComponentPool&&) = default;
    virtual ~IComponentPool() = default;

    virtual void removeElement(EntityIndex index) = 0;
    // True when the entity slot has a component here, whatever its generation.
    virtual bool contains(EntityIndex index) const = 0;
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
        if (const std::uint32_t existing = denseIndex(index); existing != kNoSlot) {
            // Replace in place. Construction happens first so a throwing
            // constructor leaves the existing element intact.
            T replacement(std::forward<Args>(args)...);
            m_components[existing] = std::move(replacement);
            m_generations[existing] = generation;
            return m_components[existing];
        }

        // Construct first, then record the slot. If construction throws, no
        // array grows and no lookup entry is written (M1-05).
        std::uint32_t& sparse = sparseSlot(index); // may allocate a page; throws first
        m_components.emplace_back(std::forward<Args>(args)...);
        const std::size_t slot = m_components.size() - 1;
        try {
            m_slots.push_back(index);
            try {
                m_generations.emplace_back(generation);
            } catch (...) {
                m_slots.pop_back();
                throw;
            }
        } catch (...) {
            m_components.pop_back();
            throw;
        }
        sparse = static_cast<std::uint32_t>(slot);
        return m_components[slot];
    }

    T* find(EntityIndex index, EntityGeneration generation)
    {
        const std::uint32_t slot = denseIndex(index);
        if (slot == kNoSlot || m_generations[slot] != generation) {
            return nullptr;
        }
        return &m_components[slot];
    }

    const T* find(EntityIndex index, EntityGeneration generation) const
    {
        const std::uint32_t slot = denseIndex(index);
        if (slot == kNoSlot || m_generations[slot] != generation) {
            return nullptr;
        }
        return &m_components[slot];
    }

    void removeElement(EntityIndex index) override
    {
        const std::uint32_t found = denseIndex(index);
        if (found == kNoSlot) {
            return;
        }

        const std::size_t slot = found;
        const std::size_t last = m_components.size() - 1;
        if (slot != last) {
            // Move the last element into the hole. Its entity index is read
            // from the dense slot array, so one lookup update is enough; the
            // previous implementation scanned the whole map here (M1-06).
            m_components[slot] = std::move(m_components[last]);
            m_slots[slot] = m_slots[last];
            m_generations[slot] = m_generations[last];
            m_pages[m_slots[slot] / kPageSize][m_slots[slot] % kPageSize] =
                static_cast<std::uint32_t>(slot);
        }

        m_components.pop_back();
        m_slots.pop_back();
        m_generations.pop_back();
        m_pages[index / kPageSize][index % kPageSize] = kNoSlot;
    }

    bool hasElement(EntityIndex index, EntityGeneration generation) const override
    {
        const std::uint32_t slot = denseIndex(index);
        return slot != kNoSlot && m_generations[slot] == generation;
    }

    bool contains(EntityIndex index) const override
    {
        return denseIndex(index) != kNoSlot;
    }

    std::size_t size() const override
    {
        return m_components.size();
    }

    // Component of an entity slot without a generation check, or nullptr. For
    // views, which take slots from another pool's live dense array.
    T* findByIndex(EntityIndex index)
    {
        const std::uint32_t slot = denseIndex(index);
        return slot != kNoSlot ? &m_components[slot] : nullptr;
    }

    // The same, trying dense slot `hint` first. Pools filled in the same
    // order keep the same dense order, so a view's follower pools usually hit
    // the hint and skip the sparse lookup.
    T* findByIndex(EntityIndex index, std::size_t hint)
    {
        if (hint < m_slots.size() && m_slots[hint] == index) {
            return &m_components[hint];
        }
        return findByIndex(index);
    }

    // Reserves dense storage, so later insertions up to `count` do not allocate.
    void reserve(std::size_t count)
    {
        m_components.reserve(count);
        m_slots.reserve(count);
        m_generations.reserve(count);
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
    static constexpr std::size_t kPageSize = 4096;
    static constexpr std::uint32_t kNoSlot = 0xFFFFFFFFu;

    std::uint32_t denseIndex(EntityIndex index) const
    {
        const std::size_t page = index / kPageSize;
        if (page >= m_pages.size() || !m_pages[page]) {
            return kNoSlot;
        }
        return m_pages[page][index % kPageSize];
    }

    // The sparse entry for an entity slot, allocating its page on first use.
    std::uint32_t& sparseSlot(EntityIndex index)
    {
        const std::size_t page = index / kPageSize;
        if (page >= m_pages.size()) {
            m_pages.resize(page + 1);
        }
        if (!m_pages[page]) {
            m_pages[page] = std::make_unique<std::uint32_t[]>(kPageSize);
            std::fill_n(m_pages[page].get(), kPageSize, kNoSlot);
        }
        return m_pages[page][index % kPageSize];
    }

    std::vector<T> m_components;
    std::vector<EntityIndex> m_slots;
    std::vector<EntityGeneration> m_generations;
    std::vector<std::unique_ptr<std::uint32_t[]>> m_pages;
};

} // namespace ge
