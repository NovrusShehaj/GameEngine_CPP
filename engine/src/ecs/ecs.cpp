#include "ecs/ecs.h"

Entity ECS::createEntity() {
    auto entity = std::make_unique<Entity>();
    m_entities.push_back(std::move(entity));
    return *m_entities.back();
}

template<typename T, typename... Args>
T& ECS::addComponent(Entity entity, Args&&... args) {
    auto component = std::make_unique<T>(std::forward<Args>(args)...);
    auto& ref = *component;
    m_components[typeid(T)].push_back(std::move(component));
    entity.m_components[typeid(T)] = &ref;
    return ref;
}

void ECS::updateSystems(float deltaTime) {
    for (auto& system : m_systems) {
        system->update(deltaTime);
    }
}
