#pragma once
#include <set>
#include "entity.h"

class System {
public:
    std::set<Entity> m_Entities;

    virtual void update(float deltaTime) = 0;

    void addEntity(Entity entity) { m_Entities.insert(entity); }
    void removeEntity(Entity entity) { m_Entities.erase(entity); }
};
