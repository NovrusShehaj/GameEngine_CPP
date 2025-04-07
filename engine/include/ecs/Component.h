#pragma once

class Component {
public:
    virtual ~Component() = default;
};

template<typename T>
struct ComponentID {
    static ComponentTypeID getID() {
        static ComponentTypeID id = m_NextID++;
        return id;
    }

private:
    static ComponentTypeID m_NextID;
};

template<typename T>
ComponentTypeID ComponentID<T>::m_NextID = 0;
