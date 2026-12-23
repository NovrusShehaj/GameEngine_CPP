// engine/src/ecs/ecs_manager.cpp
#include "ecs/ECSManager.h"

#include <stdexcept>
#include <utility>

namespace ge
{

// Shared component type-id allocator: one process-wide counter so distinct
// component types can never collide.
ComponentTypeId allocateComponentTypeId()
{
    static ComponentTypeId s_next = 0;
    if (s_next >= kMaxComponentTypes) {
        throw std::runtime_error(
            "ECS: component type limit exceeded (kMaxComponentTypes=32); "
            "raise kMaxComponentTypes before registering another component type");
    }
    return s_next++;
}

// --- Entity lifecycle -------------------------------------------------------
Entity ECSManager::createEntity()
{
    if (m_entityCount >= kMaxEntities) {
        throw std::runtime_error("ECS: entity capacity exhausted (kMaxEntities=5000)");
    }
    EntityIndex index = 0;
    if (!m_availableIndices.empty()) {
        index = m_availableIndices.front();
        m_availableIndices.pop();
    } else {
        index = static_cast<EntityIndex>(m_generations.size());
        m_generations.push_back(0);
        m_alive.push_back(false);
    }
    m_alive[index] = true;
    m_signatures[index].reset();
    ++m_entityCount;
    return Entity(this, index, m_generations[index]);
}

void ECSManager::destroyEntity(Entity entity)
{
    if (!isAlive(entity)) {
        return; // stale/foreign/unknown handles are ignored (idempotent)
    }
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
    for (auto& entry : m_pools) {
        entry.second->removeElement(index);
    }
    m_signatures[index].reset();
    for (auto& entry : m_systemEntities) {
        entry.second.erase(entity);
    }
    m_alive[index] = false;
    ++m_generations[index]; // invalidates every outstanding handle
    --m_entityCount;
    m_availableIndices.push(index);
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
void ECSManager::refreshMembership(EntityIndex index)
{
    syncSystemMembership(index, m_signatures[index]);
}

void ECSManager::syncSystemMembership(EntityIndex index, const Signature& signature)
{
    for (auto& entry : m_systemSignatures) {
        auto& members = m_systemEntities[entry.first];
        const bool matches = (signature & entry.second) == entry.second;
        const Entity handle(this, index, m_generations[index]);
        if (matches) {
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
                    auto poolIt = m_pools.find(change.typeId);
                    if (poolIt != m_pools.end()) {
                        poolIt->second->removeElement(change.entity.index());
                    }
                    m_signatures[change.entity.index()][change.typeId] = false;
                    refreshMembership(change.entity.index());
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
