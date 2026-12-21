// engine/include/ecs/ECSManager.h
// ECSManager: the sole ECS registry.
//
// Entity handles carry index, generation and a registry pointer, so the
// registry must never move: moving it would leave every outstanding handle
// pointing at a dead address (M1-07). It is neither copyable nor movable.
//
// Component type ids come from one shared allocator, pools and systems are
// uniquely owned, and structural edits requested during a system update are
// deferred until the pass ends.
//
// ECS v2 (M2-05): the entity count and the component-type count both grow on
// demand, pools are paged sparse sets, view<A, B>() iterates the dense arrays,
// CommandBuffer (ecs/command_buffer.h) records structural changes explicitly,
// and SystemScheduler (ecs/scheduler.h) runs systems on the job system from
// declared read/write sets. After warm-up (or reserveEntities/reserve<T>),
// creating and destroying entities and components does not allocate, unless
// v1 systems with signatures are registered (their member sets are std::set).
#pragma once

#include "core/log.h"
#include "ecs/Component.h"
#include "ecs/Entity.h"
#include "ecs/System.h"
#include "ecs/component_pool.h"
#include "ecs/view.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ge
{

class ECSManager
{
public:
    ECSManager() = default;
    ~ECSManager() = default;

    // Non-copyable and non-movable: every live Entity stores `this`.
    ECSManager(const ECSManager&) = delete;
    ECSManager& operator=(const ECSManager&) = delete;
    ECSManager(ECSManager&&) = delete;
    ECSManager& operator=(ECSManager&&) = delete;

    // --- Entity lifecycle -------------------------------------------------
    // The entity count grows on demand; there is no fixed capacity.
    Entity createEntity();
    // Destroying an unknown or stale handle is a no-op (idempotent by design).
    void destroyEntity(Entity entity);
    // True when the handle refers to a currently-live entity of this registry.
    bool isAlive(Entity entity) const;
    std::size_t entityCount() const
    {
        return m_entityCount;
    }

    // Builds a live handle from a slot index (kInvalidEntityIndex yields an
    // invalid handle). Used by hierarchy traversal, where only indices are
    // stored. The returned handle is invalid if the slot is dead.
    Entity findEntity(EntityIndex index) const;

    // Number of entity slots ever allocated (a bound for index sweeps). Slots
    // are reused, so this is an upper bound on live entity indices, not a count
    // of live entities.
    std::size_t capacity() const
    {
        return m_generations.size();
    }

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

    // Every entity that has all of Ts (a type may be const-qualified for
    // read-only access). See ecs/view.h for the iteration rules.
    template <typename... Ts>
    View<Ts...> view();

    // Pre-sizes storage, so creating up to `count` entities (or components of
    // type T) afterwards does not allocate.
    void reserveEntities(std::size_t count);
    template <typename T>
    void reserve(std::size_t count);

    // While locked, any structural change (create/destroy entity, add/remove
    // component) is a fatal error. SystemScheduler locks the registry while
    // systems run in parallel; they must record changes in a CommandBuffer.
    void lockStructure(bool locked)
    {
        m_structureLocked.store(locked, std::memory_order_release);
    }
    bool structureLocked() const
    {
        return m_structureLocked.load(std::memory_order_acquire);
    }

    // --- Systems -----------------------------------------------------------
    // Registers a uniquely owned system; returns a borrowed pointer for event
    // wiring. Ownership stays with the manager.
    template <typename T, typename... Args>
    T* registerSystem(Args&&... args);

    // Declares that system T processes entities having all listed components.
    template <typename T, typename... Components>
    void setSystemSignature();

    // Registered (non-owning) system lookup.
    template <typename T>
    T* getSystem();

    // Applies queued structural changes. Call once after the frame's systems
    // have run so edits requested outside a system pass take effect.
    void flushDeferred();

    void updateSystems(float deltaTime);

    bool isUpdating() const
    {
        return m_inUpdatePass;
    }

    // Minimal move-only type-erased callable. std::function requires a
    // copy-constructible target, and a deferred payload can hold a move-only
    // component (M1-04), so the applier cannot be a std::function. Public
    // because the template implementations in ECSManager.inl construct it.
    class DeferredApply
    {
    public:
        DeferredApply() = default;

        template <typename Fn>
            requires(!std::is_same_v<std::remove_cvref_t<Fn>, DeferredApply>)
        explicit DeferredApply(Fn&& fn)
            : m_self(std::make_unique<Model<std::decay_t<Fn>>>(std::forward<Fn>(fn)))
        {
        }

        DeferredApply(DeferredApply&&) noexcept = default;
        DeferredApply& operator=(DeferredApply&&) noexcept = default;
        DeferredApply(const DeferredApply&) = delete;
        DeferredApply& operator=(const DeferredApply&) = delete;
        ~DeferredApply() = default;

        explicit operator bool() const
        {
            return m_self != nullptr;
        }

        void operator()(ECSManager& manager)
        {
            if (m_self) {
                m_self->invoke(manager);
            }
        }

    private:
        struct Concept {
            Concept() = default;
            Concept(const Concept&) = default;
            Concept& operator=(const Concept&) = default;
            Concept(Concept&&) = default;
            Concept& operator=(Concept&&) = default;
            virtual ~Concept() = default;
            virtual void invoke(ECSManager& manager) = 0;
        };

        template <typename Fn>
        struct Model final : Concept {
            explicit Model(Fn&& fn) : callable(std::forward<Fn>(fn)) {}
            void invoke(ECSManager& manager) override
            {
                callable(manager);
            }
            Fn callable;
        };

        std::unique_ptr<Concept> m_self;
    };

private:
    friend class Entity; // Entity validity checks read the arrays below.

    struct PendingChange {
        // Deferred structural edit, applied after the current update pass.
        enum class Kind : std::uint8_t { AddComponent, RemoveComponent, DestroyEntity } kind;
        Entity entity{};
        ComponentTypeId typeId = 0;
        // Typed applier built at enqueue time; owns the constructed payload.
        DeferredApply apply;
    };

    bool isValidHandle(Entity entity) const;

    IComponentPool* poolForType(ComponentTypeId id);
    const IComponentPool* poolForTypeConst(ComponentTypeId id) const;

    System* system(std::type_index type)
    {
        auto it = m_systems.find(type);
        return it != m_systems.end() ? it->second.get() : nullptr;
    }

    void syncSystemMembership(EntityIndex index);
    bool matches(EntityIndex index, const Signature& signature) const;
    template <typename T>
    ComponentPool<T>& ensurePool();
    void applyDeferredChanges();
    void destroyEntityImmediate(Entity entity);
    template <typename T>
    void applyRemoveComponent(EntityIndex index, ComponentTypeId typeId);

    // Free entity slots, oldest first (a ring buffer: reusing slots in FIFO
    // order without the per-chunk allocations of std::queue).
    std::vector<EntityIndex> m_freeRing;
    std::size_t m_freeHead = 0;
    std::size_t m_freeCount = 0;
    void pushFree(EntityIndex index);
    EntityIndex popFree();

    std::vector<EntityGeneration> m_generations;
    std::vector<bool> m_alive;

    // Indexed by ComponentTypeId; grows as new component types appear.
    std::vector<std::unique_ptr<IComponentPool>> m_pools;
    std::unordered_map<std::type_index, std::unique_ptr<System>> m_systems;
    // Registration order; updateSystems() runs systems in it. Iterating the
    // hash map instead ran them in an order that could change between
    // compilers, platforms and builds.
    std::vector<std::type_index> m_systemOrder;
    std::unordered_map<std::type_index, Signature> m_systemSignatures;
    std::unordered_map<std::type_index, std::set<Entity>> m_systemEntities;

    std::vector<PendingChange> m_pending;
    bool m_inUpdatePass = false;
    std::atomic<bool> m_structureLocked{false};

    std::size_t m_entityCount = 0;
};

} // namespace ge

#include "ecs/ECSManager.inl"
