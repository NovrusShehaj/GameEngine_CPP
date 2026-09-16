// engine/src/ecs/ecs_manager.cpp (PR-05)
#include "ecs/ECSManager.h"

#include <stdexcept>
#include <utility>

namespace ge {

// Shared component type-id allocator (PR-05): one process-wide counter so
// distinct component types can never collide.
ComponentTypeId allocateComponentTypeId() {
    static ComponentTypeId s_next = 0;
    if (s_next >= kMaxComponentTypes) {
        throw std::runtime_error(
            "ECS: component type limit exceeded (kMaxComponentTypes=32)");
    }
    return s_next++;
}

// --- Entity lifecycle -------------------------------------------------------
Entity ECSManager::createEntity() {
    if (m_entityCount >= kMaxEntities) {
        throw std::runtime_error("ECS: entity capacity exhausted (kMaxEntities=5000)");
    }
    EntityIndex index;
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

void ECSManager::destroyEntity(Entity entity) {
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

void ECSManager::destroyEntityImmediate(Entity entity) {
    const EntityIndex index = entity.index();

    // Remove components first so pools observe valid generations.
    for (auto& [typeId, poolPtr] : m_pools) {
        (void)typeId;
        poolPtr->removeElement(index);
    }
    m_signatures[index].reset();
    for (auto& [type, members] : m_systemEntities) {
        (void)type;
        members.erase(entity);
    }
    m_alive[index] = false;
    ++m_generations[index]; // invalidates all outstanding handles
    --m_entityCount;
    m_availableIndices.push(index);
}

bool ECSManager::isAlive(Entity entity) const {
    if (!entity.isValid() || entity.registry() != this) {
        return false; // null or foreign-registry handle
    }
    const auto index = entity.index();
    if (index >= m_alive.size() || !m_alive[index]) {
        return false;
    }
    return m_generations[index] == entity.generation();
}

// --- Scheduling -------------------------------------------------------------
void ECSManager::updateSystems(float deltaTime) {
    m_inUpdatePass = true;
    for (auto& [type, sys] : m_systems) {
        (void)type;
        const auto it = m_systemEntities.find(type);
        if (it != m_systemEntities.end()) {
            sys->update(deltaTime, it->second);
        }
    }
    m_inUpdatePass = false;
    applyDeferredChanges();
}

// --- Internals ----------------------------------------------------------------
void ECSManager::syncSystemMembership(EntityIndex index, const Signature& signature) {
    for (auto& [type, sig] : m_systemSignatures) {
        auto& members = m_systemEntities[type];
        const bool matches = (signature & sig) == sig;
        if (matches) {
            members.insert(Entity(this, index, m_generations[index]));
        } else {
            members.erase(Entity(this, index, m_generations[index]));
        }
    }
}

void ECSManager::applyDeferredChanges() {
    // Changes may enqueue further changes; iterate until a fixed point.
    while (!m_pending.empty()) {
        std::vector<PendingChange> batch = std::move(m_pending);
        m_pending.clear();
        for (auto& change : batch) {
            switch (change.kind) {
            case PendingChange::Kind::AddComponent:
                if (isAlive(change.entity) && change.apply) {
                    change.apply(*this);
                }
                break;
            case PendingChange::Kind::RemoveComponent:
                if (isAlive(change.entity)) {
                    auto it = m_pools.find(change.typeId);
                    if (it != m_pools.end()) {
                        it->second->removeElement(change.entity.index());
                    }
                    m_signatures[change.entity.index()][change.typeId] = false;
                    syncSystemMembership(change.entity.index(),
                                         m_signatures[change.entity.index()]);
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
