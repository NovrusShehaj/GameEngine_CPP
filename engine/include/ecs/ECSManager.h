#pragma once
#include <array>
#include <memory>
#include <unordered_map>
#include "entity.h"
#include "component.h"
#include "system.h"

class ECSManager {
public:
    Entity createEntity();
    void destroyEntity(Entity entity);

    template<typename T, typename... Args>
    T& addComponent(Entity entity, Args&&... args);

    template<typename T>
    void removeComponent(Entity entity);

    template<typename T>
    T& getComponent(Entity entity);

    template<typename T>
    bool hasComponent(Entity entity);

    template<typename T, typename... Args>
    std::shared_ptr<T> registerSystem(Args&&... args);

    template<typename T>
    void setSystemSignature(Signature signature);

private:
    std::queue<EntityID> m_AvailableEntities;
    std::array<Signature, MAX_ENTITIES> m_Signatures;
    std::unordered_map<ComponentTypeID, std::shared_ptr<IComponentPool>> m_ComponentPools;
    std::unordered_map<std::type_index, std::shared_ptr<System>> m_Systems;

    EntityID m_EntityCount = 0;
};
