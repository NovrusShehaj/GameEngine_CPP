// engine/src/ecs/ecs_manager.cpp
#include "ecs/ECSManager.h"

#include <algorithm>
#include <atomic>
#include <stdexcept>
#include <utility>

namespace ge
{

// Shared component type-id allocator: one process-wide counter so distinct
// component types can never collide.
namespace
{
std::atomic<std::uint32_t> s_nextComponentType{0};
}

ComponentTypeId allocateComponentTypeId()
{
    const std::uint32_t id = s_nextComponentType.fetch_add(1, std::memory_order_relaxed);
    if (id >= 0xFFFFu) {
        throw std::runtime_error("ECS: all 65,535 component type ids are in use");
    }
    return static_cast<ComponentTypeId>(id);
}

ComponentTypeId componentTypeCount()
{
    return static_cast<ComponentTypeId>(
        std::min<std::uint32_t>(s_nextComponentType.load(std::memory_order_relaxed), 0xFFFFu));
}

// --- Entity lifecycle -------------------------------------------------------
Entity ECSManager::createEntity()
{
    GE_ASSERT(!structureLocked(), "createEntity while the registry is locked");
    EntityIndex index = 0;
    if (m_freeCount > 0) {
        index = popFree();
    } else {
        if (m_generations.size() >= kInvalidEntityIndex) {
            throw std::runtime_error("ECS: entity index space exhausted");
        }
        index = static_cast<EntityIndex>(m_generations.size());
        m_generations.push_back(0);
        m_alive.push_back(false);
    }
    m_alive[index] = true;
    ++m_entityCount;
    return Entity(this, index, m_generations[index]);
}

void ECSManager::destroyEntity(Entity entity)
{
    if (!isAlive(entity)) {
        return; // stale/foreign/unknown handles are ignored (idempotent)
    }
    GE_ASSERT(!structureLocked(), "destroyEntity while the registry is locked");
    if (m_inUpdatePass) {
        PendingChange change;
        change.kind = PendingChange::Kind::DestroyEntity;
        change.entity = entity;
        m_pending.push_back(std::move(change));
        return;
    }
    destroyEntityImmediate(entity);
}

void ECSManager::destroyEntityImmediate(Entity entity)
{
    const EntityIndex index = entity.index();

    // Remove components first so pools observe valid generations.
    for (auto& pool : m_pools) {
        if (pool) {
            pool->removeElement(index);
        }
    }
    for (auto& entry : m_systemEntities) {
        entry.second.erase(entity);
    }
    m_alive[index] = false;
    ++m_generations[index]; // invalidates every outstanding handle
    --m_entityCount;
    pushFree(index);
}

void ECSManager::pushFree(EntityIndex index)
{
    if (m_freeCount == m_freeRing.size()) {
        // Grow, unrolling the ring so the oldest free slot is first again.
        std::vector<EntityIndex> grown;
        grown.reserve(std::max<std::size_t>(64, m_freeRing.size() * 2));
        for (std::size_t i = 0; i < m_freeCount; ++i) {
            grown.push_back(m_freeRing[(m_freeHead + i) % m_freeRing.size()]);
        }
        grown.resize(grown.capacity());
        m_freeRing.swap(grown);
        m_freeHead = 0;
    }
    m_freeRing[(m_freeHead + m_freeCount) % m_freeRing.size()] = index;
    ++m_freeCount;
}

EntityIndex ECSManager::popFree()
{
    const EntityIndex index = m_freeRing[m_freeHead];
    m_freeHead = (m_freeHead + 1) % m_freeRing.size();
    --m_freeCount;
    return index;
}

void ECSManager::reserveEntities(std::size_t count)
{
    m_generations.reserve(count);
    m_alive.reserve(count);
    if (m_freeRing.size() < count) {
        std::vector<EntityIndex> grown;
        grown.reserve(count);
        for (std::size_t i = 0; i < m_freeCount; ++i) {
            grown.push_back(m_freeRing[(m_freeHead + i) % m_freeRing.size()]);
        }
        grown.resize(count);
        m_freeRing.swap(grown);
        m_freeHead = 0;
    }
}

bool ECSManager::isAlive(Entity entity) const
{
    if (!entity.isValid() || entity.registry() != this) {
        return false; // null or foreign-registry handle
    }
    const EntityIndex index = entity.index();
    if (index >= m_alive.size() || !m_alive[index]) {
        return false;
    }
    return m_generations[index] == entity.generation();
}

Entity ECSManager::findEntity(EntityIndex index) const
{
    if (index >= m_alive.size() || !m_alive[index]) {
        return Entity{};
    }
    return Entity(this, index, m_generations[index]);
}

// --- Scheduling -------------------------------------------------------------
void ECSManager::updateSystems(float deltaTime)
{
    if (m_inUpdatePass) {
        GE_LOG_ERROR("ECSManager::updateSystems called re-entrantly; ignoring");
        return;
    }

    // The flag is cleared on every exit, including an exception thrown by a
    // system. Without the guard, a throwing system left the manager marked as
    // mid-pass forever: every later updateSystems() was refused as re-entrant
    // and structural edits stayed deferred. Changes queued before the throw
    // stay queued and are applied by the next flushDeferred() or pass.
    struct UpdatePassGuard {
        bool& flag;
        explicit UpdatePassGuard(bool& target) : flag(target) {}
        UpdatePassGuard(const UpdatePassGuard&) = delete;
        UpdatePassGuard& operator=(const UpdatePassGuard&) = delete;
        UpdatePassGuard(UpdatePassGuard&&) = delete;
        UpdatePassGuard& operator=(UpdatePassGuard&&) = delete;
        ~UpdatePassGuard()
        {
            flag = false;
        }
    };
    m_inUpdatePass = true;
    {
        const UpdatePassGuard guard{m_inUpdatePass};
        // Registration order. Indexed rather than range-based, so a system
        // registered during the pass cannot invalidate the iteration.
        for (std::size_t i = 0; i < m_systemOrder.size(); ++i) {
            const std::type_index type = m_systemOrder[i];
            const auto systemIt = m_systems.find(type);
            const auto membersIt = m_systemEntities.find(type);
            if (systemIt != m_systems.end() && membersIt != m_systemEntities.end()) {
                systemIt->second->update(deltaTime, membersIt->second);
            }
        }
    }
    applyDeferredChanges();
}

void ECSManager::flushDeferred()
{
    if (m_inUpdatePass) {
        return; // applied when the pass ends
    }
    applyDeferredChanges();
}

// --- Internals ----------------------------------------------------------------
bool ECSManager::matches(EntityIndex index, const Signature& signature) const
{
    for (const ComponentTypeId typeId : signature.types()) {
        const IComponentPool* pool = poolForTypeConst(typeId);
        if (pool == nullptr || !pool->contains(index)) {
            return false;
        }
    }
    return true;
}

void ECSManager::syncSystemMembership(EntityIndex index)
{
    for (auto& entry : m_systemSignatures) {
        auto& members = m_systemEntities[entry.first];
        const Entity handle(this, index, m_generations[index]);
        if (matches(index, entry.second)) {
            members.insert(handle);
        } else {
            members.erase(handle);
        }
    }
}

void ECSManager::applyDeferredChanges()
{
    // Changes may enqueue further changes; iterate until a fixed point. A
    // bound guards against a system that reschedules work forever.
    int passes = 0;
    constexpr int kMaxDeferredPasses = 64;
    while (!m_pending.empty()) {
        if (++passes > kMaxDeferredPasses) {
            GE_LOG_ERROR("ECS: deferred structural changes did not converge after "
                         << kMaxDeferredPasses << " passes; discarding " << m_pending.size()
                         << " pending change(s)");
            m_pending.clear();
            return;
        }

        std::vector<PendingChange> batch;
        batch.swap(m_pending);
        for (auto& change : batch) {
            switch (change.kind) {
            case PendingChange::Kind::AddComponent:
                if (isAlive(change.entity) && change.apply) {
                    change.apply(*this);
                }
                break;
            case PendingChange::Kind::RemoveComponent:
                if (isAlive(change.entity)) {
                    if (IComponentPool* pool = poolForType(change.typeId)) {
                        pool->removeElement(change.entity.index());
                    }
                    syncSystemMembership(change.entity.index());
                }
                break;
            case PendingChange::Kind::DestroyEntity:
                if (isAlive(change.entity)) {
                    destroyEntityImmediate(change.entity);
                }
                break;
            }
        }
    }
}

} // namespace ge
