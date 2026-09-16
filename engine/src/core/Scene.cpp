// engine/src/core/Scene.cpp (PR-11)
#include "core/Scene.h"

namespace ge {

Entity Scene::createEntity(const std::string& name) {
    Entity entity = m_ecs.createEntity();

    Transform t;
    m_transforms.emplace(entity.index(), t);
    m_hierarchy.emplace(entity.index(), HierarchyComponent{});
    if (!name.empty()) {
        m_names.emplace(entity.index(), name);
    }
    return entity;
}

void Scene::destroyEntity(Entity entity) {
    if (!m_ecs.isAlive(entity)) {
        return;
    }
    const EntityIndex index = entity.index();
    const auto hierIt = m_hierarchy.find(index);

    // Reparent children to root.
    if (hierIt != m_hierarchy.end()) {
        for (EntityIndex child : hierIt->second.children) {
            auto childHier = m_hierarchy.find(child);
            if (childHier != m_hierarchy.end()) {
                childHier->second.parent = kInvalidEntityIndex;
            }
        }
        // Detach from own parent's child list.
        if (hierIt->second.parent != kInvalidEntityIndex) {
            auto parentHier = m_hierarchy.find(hierIt->second.parent);
            if (parentHier != m_hierarchy.end()) {
                auto& siblings = parentHier->second.children;
                for (std::size_t i = 0; i < siblings.size(); ++i) {
                    if (siblings[i] == index) {
                        siblings[i] = siblings.back();
                        siblings.pop_back();
                        break;
                    }
                }
            }
        }
    }

    m_ecs.destroyEntity(entity);
    m_transforms.erase(index);
    m_hierarchy.erase(index);
    m_names.erase(index);
}

bool Scene::setParent(Entity child, Entity parent) {
    if (!m_ecs.isAlive(child)) {
        return false;
    }
    const EntityIndex childIndex = child.index();

    EntityIndex parentIndex = kInvalidEntityIndex;
    if (parent.isValid() && m_ecs.isAlive(parent)) {
        parentIndex = parent.index();
    }

    if (parentIndex != kInvalidEntityIndex) {
        if (parentIndex == childIndex) {
            return false; // self-parent is a trivial cycle
        }
        if (isAncestorOf(childIndex, parentIndex)) {
            return false; // would create a cycle
        }
    }

    auto childHier = m_hierarchy.find(childIndex);
    if (childHier == m_hierarchy.end()) {
        return false;
    }

    // Detach from the current parent.
    if (childHier->second.parent != kInvalidEntityIndex) {
        auto oldParent = m_hierarchy.find(childHier->second.parent);
        if (oldParent != m_hierarchy.end()) {
            auto& siblings = oldParent->second.children;
            for (std::size_t i = 0; i < siblings.size(); ++i) {
                if (siblings[i] == childIndex) {
                    siblings[i] = siblings.back();
                    siblings.pop_back();
                    break;
                }
            }
        }
    }

    childHier->second.parent = parentIndex;
    if (parentIndex != kInvalidEntityIndex) {
        m_hierarchy[parentIndex].children.push_back(childIndex);
    }
    return true;
}

Transform* Scene::transform(Entity entity) {
    if (!m_ecs.isAlive(entity)) {
        return nullptr;
    }
    auto it = m_transforms.find(entity.index());
    return it != m_transforms.end() ? &it->second : nullptr;
}

const Transform* Scene::transform(Entity entity) const {
    if (!m_ecs.isAlive(entity)) {
        return nullptr;
    }
    auto it = m_transforms.find(entity.index());
    return it != m_transforms.end() ? &it->second : nullptr;
}

glm::mat4 Scene::worldMatrix(Entity entity) const {
    const Transform* t = transform(entity);
    if (t == nullptr) {
        return glm::mat4(1.0f);
    }

    // Walk up to the root collecting ancestors, then compose root-most first.
    std::vector<const Transform*> chain;
    EntityIndex current = entity.index();
    const auto hierIt = m_hierarchy.find(current);
    EntityIndex parent = hierIt != m_hierarchy.end() ? hierIt->second.parent
                                                     : kInvalidEntityIndex;
    while (parent != kInvalidEntityIndex) {
        auto parentTransform = m_transforms.find(parent);
        if (parentTransform != m_transforms.end()) {
            chain.push_back(&parentTransform->second);
        }
        auto parentHier = m_hierarchy.find(parent);
        parent = parentHier != m_hierarchy.end() ? parentHier->second.parent
                                                 : kInvalidEntityIndex;
    }

    glm::mat4 world = t->localMatrix();
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        world = (*it)->localMatrix() * world;
    }
    return world;
}

bool Scene::isAncestorOf(EntityIndex ancestor, EntityIndex node) const {
    EntityIndex current = node;
    while (current != kInvalidEntityIndex) {
        if (current == ancestor) {
            return true;
        }
        auto hierIt = m_hierarchy.find(current);
        current = hierIt != m_hierarchy.end() ? hierIt->second.parent
                                              : kInvalidEntityIndex;
    }
    return false;
}

} // namespace ge
