// engine/include/ecs/ECSManager.h
// ECSManager (PR-05): the sole ECS registry. Entity handles are validated
// (index + generation + registry), component pools and systems are uniquely
// owned, component type ids come from one shared allocator, and structural
// edits during System::update are deferred until the update pass completes.
#pragma once

#include "ecs/Component.h"
#include "ecs/Entity.h"
#include "ecs/System.h"
#include "ecs/component_pool.h"
#include "core/log.h"

#include <array>
#include <functional>
#include <type_traits>
#include <bitset>
#include <cstdint>
#include <memory>
#include <queue>
#include <set>
#include <typeindex>
#include <unordered_map>
#include <vector>

namespace ge {

inline constexpr EntityIndex kMaxEntities = 5000;

class ECSManager {
public:
    ECSManager() = default;

    // Non-copyable (owns type-erased pools via unique_ptr). Movable for
    // storage convenience.
    ECSManager(const ECSManager&) = delete;
    ECSManager& operator=(const ECSManager&) = delete;
    ECSManager(ECSManager&&) = default;
    ECSManager& operator=(ECSManager&&) = default;

    // --- Entity lifecycle -------------------------------------------------
    // Throws std::runtime_error when the kMaxEntities capacity is exhausted.
    Entity createEntity();
    // Destroying an unknown/stale handle is a no-op (idempotent by design).
    void destroyEntity(Entity entity);
    // True when the handle refers to a currently-live entity of this registry.
    bool isAlive(Entity entity) const;
    std::size_t entityCount() const { return m_entityCount; }

    // --- Components --------------------------------------------------------
    // Adding the same component type twice replaces the existing value.
    // Structural edits during a system update pass are deferred.
    template <typename T, typename... Args>
    T& addComponent(Entity entity, Args&&... args);
    template <typename T>
    void removeComponent(Entity entity);
    template <typename T>
    T* tryGetComponent(Entity entity);
    template <typename T>
    const T* tryGetComponent(Entity entity) const;
    template <typename T>
    bool hasComponent(Entity entity) const;
    template <typename T>
    std::size_t componentCount() const;

    // --- Systems -----------------------------------------------------------
    // Registers a uniquely owned system; returns a raw pointer for event
    // wiring (ownership stays with the manager).
    template <typename T, typename... Args>
    T* registerSystem(Args&&... args);

    // Declares that system T processes entities having all listed components.
    template <typename T, typename... Components>
    void setSystemSignature();

    void updateSystems(float deltaTime);

private:
    friend class Entity; // Entity validity checks read the arrays below.

    struct PendingChange {
        // Deferred structural edit (applied after the current update pass).
        enum class Kind { AddComponent, RemoveComponent, DestroyEntity } kind;
        Entity entity;
        ComponentTypeId typeId = 0;
        // For AddComponent: typed applier created at enqueue time; receives
        // the manager so it stays correct even if the manager itself moved.
        std::function<void(ECSManager&)> apply;
    };

    bool isValidHandle(Entity entity) const;

    IComponentPool* pool(ComponentTypeId id) {
        auto it = m_pools.find(id);
        return it != m_pools.end() ? it->second.get() : nullptr;
    }
    const IComponentPool* pool(ComponentTypeId id) const {
        auto it = m_pools.find(id);
        return it != m_pools.end() ? it->second.get() : nullptr;
    }

    System* system(std::type_index type) {
        auto it = m_systems.find(type);
        return it != m_systems.end() ? it->second.get() : nullptr;
    }

    void syncSystemMembership(EntityIndex index, const Signature& signature);
    void applyDeferredChanges();
    void destroyEntityImmediate(Entity entity);

    // Type-erased pool lookup used by the template implementations in
    // ECSManager.inl (kept out-of-line to keep this header lean).
    IComponentPool* poolForType(ComponentTypeId id);
    const IComponentPool* poolForTypeConst(ComponentTypeId id) const;
    template <typename T>
    void applyRemoveComponent(EntityIndex index, ComponentTypeId typeId);

    std::queue<EntityIndex> m_availableIndices;
    std::vector<EntityGeneration> m_generations;
    std::vector<bool> m_alive;
    std::array<Signature, kMaxEntities> m_signatures{};

    std::unordered_map<ComponentTypeId, std::unique_ptr<IComponentPool>> m_pools;
    std::unordered_map<std::type_index, std::unique_ptr<System>> m_systems;
    std::unordered_map<std::type_index, Signature> m_systemSignatures;
    std::unordered_map<std::type_index, std::set<Entity>> m_systemEntities;

    std::vector<PendingChange> m_pending;
    bool m_inUpdatePass = false;

    std::size_t m_entityCount = 0;
};

} // namespace ge

#include "ecs/ECSManager.inl"
