#pragma once
#include <cstdint>
#include <bitset>
#include <array>

using EntityID = uint32_t;
using ComponentTypeID = uint8_t;

constexpr EntityID MAX_ENTITIES = 5000;
constexpr ComponentTypeID MAX_COMPONENTS = 32;

class Entity {
public:
    Entity(EntityID id) : m_ID(id) {}

    EntityID getID() const { return m_ID; }

    template<typename T>
    bool hasComponent() const;

    template<typename T, typename... Args>
    T& addComponent(Args&&... args);

    template<typename T>
    T& getComponent();

private:
    EntityID m_ID;
};
