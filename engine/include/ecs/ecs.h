// engine/include/ecs/ecs.h
#pragma once
#include <vector>
#include <memory>
#include <unordered_map>

class Component;
class Entity;
class System;

class ECS {
public:
    Entity createEntity();
    void destroyEntity(Entity entity);

    template<typename T, typename... Args>
    T& addComponent(Entity entity, Args&&... args);

    template<typename T>
    void removeComponent(Entity entity);

    template<typename T>
    T* getComponent(Entity entity);

    void updateSystems(float deltaTime);

private:
    std::vector<std::unique_ptr<Entity>> m_entities;
    std::vector<std::unique_ptr<System>> m_systems;
    // Component storage
};
