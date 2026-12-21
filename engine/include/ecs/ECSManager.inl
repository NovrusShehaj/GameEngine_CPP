// engine/include/ecs/ECSManager.inl
// Template implementations for ECSManager, included at the end of
// ECSManager.h so consumers get complete definitions from the public header.

namespace ge
{

// --- Components -------------------------------------------------------------
template <typename T, typename... Args>
T& ECSManager::addComponent(Entity entity, Args&&... args)
{
    GE_ASSERT(isAlive(entity), "addComponent on dead/foreign entity");
    const ComponentTypeId typeId = ComponentType<T>::id();

    if (m_inUpdatePass) {
        // Deferred add (M1-04): construct the component exactly once, directly
        // inside a heap payload the deferred change owns. The previous
        // implementation built a thread_local placeholder *and* a second
        // payload from the same forwarding references, which left move-only
        // components moved-from and doubled every constructor call.
        auto payload = std::make_unique<T>(std::forward<Args>(args)...);
        T& payloadRef = *payload;

        PendingChange change;
        change.kind = PendingChange::Kind::AddComponent;
        change.entity = entity;
        change.typeId = typeId;
        change.apply =
            DeferredApply([payload = std::move(payload), entity, typeId](ECSManager& mgr) mutable {
                auto* typedPool = static_cast<ComponentPool<T>*>(mgr.poolForType(typeId));
                if (typedPool == nullptr) {
                    auto owned = std::make_unique<ComponentPool<T>>();
                    typedPool = owned.get();
                    mgr.m_pools.emplace(typeId, std::move(owned));
                }
                // Move the finished payload in; no argument is forwarded twice.
                typedPool->emplace(entity.index(), entity.generation(), std::move(*payload));
                mgr.m_signatures[entity.index()][typeId] = true;
                mgr.syncSystemMembership(entity.index(), mgr.m_signatures[entity.index()]);
            });
        m_pending.push_back(std::move(change));

        // The caller receives the live payload. It is stable until the deferred
        // pass moves it into the pool at the end of the current update; code
        // must not retain the reference past that point.
        return payloadRef;
    }

    auto* typedPool = static_cast<ComponentPool<T>*>(poolForType(typeId));
    if (typedPool == nullptr) {
        auto owned = std::make_unique<ComponentPool<T>>();
        typedPool = owned.get();
        m_pools.emplace(typeId, std::move(owned));
    }
    T& component =
        typedPool->emplace(entity.index(), entity.generation(), std::forward<Args>(args)...);
    m_signatures[entity.index()][typeId] = true;
    syncSystemMembership(entity.index(), m_signatures[entity.index()]);
    return component;
}

template <typename T>
void ECSManager::removeComponent(Entity entity)
{
    if (!isAlive(entity)) {
        return; // removing from a dead entity is a no-op
    }
    const ComponentTypeId typeId = ComponentType<T>::id();
    if (m_inUpdatePass) {
        PendingChange change;
        change.kind = PendingChange::Kind::RemoveComponent;
        change.entity = entity;
        change.typeId = typeId;
        m_pending.push_back(std::move(change));
        return;
    }
    applyRemoveComponent<T>(entity.index(), typeId);
}

template <typename T>
T* ECSManager::tryGetComponent(Entity entity)
{
    if (!isAlive(entity)) {
        return nullptr;
    }
    auto* typedPool = static_cast<ComponentPool<T>*>(poolForType(ComponentType<T>::id()));
    if (typedPool == nullptr) {
        return nullptr;
    }
    return typedPool->find(entity.index(), entity.generation());
}

template <typename T>
const T* ECSManager::tryGetComponent(Entity entity) const
{
    if (!isAlive(entity)) {
        return nullptr;
    }
    const auto* typedPool =
        static_cast<const ComponentPool<T>*>(poolForTypeConst(ComponentType<T>::id()));
    if (typedPool == nullptr) {
        return nullptr;
    }
    return typedPool->find(entity.index(), entity.generation());
}

template <typename T>
bool ECSManager::hasComponent(Entity entity) const
{
    return tryGetComponent<T>(entity) != nullptr;
}

// Number of live components of type T across all entities (diagnostics/tests).
template <typename T>
std::size_t ECSManager::componentCount() const
{
    const auto* typedPool =
        static_cast<const ComponentPool<T>*>(poolForTypeConst(ComponentType<T>::id()));
    return typedPool != nullptr ? typedPool->size() : 0;
}

// --- Systems ------------------------------------------------------------------
template <typename T, typename... Args>
T* ECSManager::registerSystem(Args&&... args)
{
    static_assert(std::is_base_of_v<System, T>, "Systems must derive from ge::System");
    auto systemPtr = std::make_unique<T>(std::forward<Args>(args)...);
    T* raw = systemPtr.get();
    const auto result = m_systems.emplace(std::type_index(typeid(T)), std::move(systemPtr));
    if (!result.second) {
        // Duplicate registration returns the existing instance.
        return static_cast<T*>(result.first->second.get());
    }
    m_systemOrder.push_back(std::type_index(typeid(T)));
    // A signature declared before the system was registered applies now. Its
    // membership set is already current: setSystemSignature() builds it, and
    // component changes keep it up to date, whether or not the system exists.
    if (const auto stored = m_systemSignatures.find(std::type_index(typeid(T)));
        stored != m_systemSignatures.end()) {
        static_cast<System*>(raw)->m_signature = stored->second;
    }
    return raw;
}

template <typename T>
T* ECSManager::getSystem()
{
    static_assert(std::is_base_of_v<System, T>, "Systems must derive from ge::System");
    return static_cast<T*>(system(std::type_index(typeid(T))));
}

template <typename T, typename... Components>
void ECSManager::setSystemSignature()
{
    static_assert(std::is_base_of_v<System, T>, "Systems must derive from ge::System");

    Signature signature;
    ((signature[ComponentType<Components>::id()] = true), ...);
    m_systemSignatures[std::type_index(typeid(T))] = signature;

    System* sys = system(std::type_index(typeid(T)));
    if (sys != nullptr) {
        sys->m_signature = signature;
    }

    // Refresh membership for all live entities against the new signature. This
    // runs even before the system is registered (returning early here left
    // out every entity that already matched), and registerSystem() picks the
    // stored signature up.
    std::set<Entity>& members = m_systemEntities[std::type_index(typeid(T))];
    members.clear();
    for (EntityIndex index = 0; index < m_generations.size(); ++index) {
        if (!m_alive[index]) {
            continue;
        }
        if ((m_signatures[index] & signature) == signature) {
            members.insert(Entity(this, index, m_generations[index]));
        }
    }
}

// --- internals -----------------------------------------------------------------
inline IComponentPool* ECSManager::poolForType(ComponentTypeId id)
{
    auto it = m_pools.find(id);
    return it != m_pools.end() ? it->second.get() : nullptr;
}

inline const IComponentPool* ECSManager::poolForTypeConst(ComponentTypeId id) const
{
    auto it = m_pools.find(id);
    return it != m_pools.end() ? it->second.get() : nullptr;
}

template <typename T>
void ECSManager::applyRemoveComponent(EntityIndex index, ComponentTypeId typeId)
{
    auto* typedPool = static_cast<ComponentPool<T>*>(poolForType(typeId));
    if (typedPool != nullptr) {
        typedPool->removeElement(index);
    }
    m_signatures[index][typeId] = false;
    syncSystemMembership(index, m_signatures[index]);
}

} // namespace ge
