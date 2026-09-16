// engine/include/core/Scene.h
// Scene (PR-11): owns entities via the finished ECS, per-entity Transforms,
// parent links (with cycle prevention), and the scene camera. GPU resources
// are never owned here; the renderer consumes scene data, so destroying a
// scene never touches GL state.
#pragma once

#include "core/Camera.h"
#include "core/Transform.h"
#include "ecs/ECSManager.h"

#include <glm/glm.hpp>

#include <string>
#include <unordered_map>
#include <vector>

namespace ge {

// Per-entity scene data components (plain value types, stored per scene).
struct HierarchyComponent {
    EntityIndex parent = kInvalidEntityIndex; // kInvalidEntityIndex = root
    std::vector<EntityIndex> children;
};

struct NameComponent {
    std::string name;
};

class Scene {
public:
    explicit Scene(ECSManager& ecs) : m_ecs(ecs) {}

    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;
    Scene(Scene&&) = default;
    Scene& operator=(Scene&&) = default;

    // Creates an entity registered in both the ECS and the scene's transform
    // hierarchy. Throws when the ECS is exhausted.
    Entity createEntity(const std::string& name = "");

    // Destroys the entity and reparents its children to the scene root.
    void destroyEntity(Entity entity);

    // Sets `child`'s parent to `parent` (kInvalid handle or a dead entity
    // makes the child a root). Returns false and does nothing when the change
    // would create a cycle (parent already has `child` as an ancestor).
    bool setParent(Entity child, Entity parent);

    bool isAlive(Entity entity) const { return m_ecs.isAlive(entity); }
    std::size_t entityCount() const { return m_ecs.entityCount(); }

    // Transform access. Returns nullptr for foreign entities.
    Transform* transform(Entity entity);
    const Transform* transform(Entity entity) const;

    // World matrix of the entity (root composition included).
    glm::mat4 worldMatrix(Entity entity) const;

    // Scene camera (PR-11): owned by the scene, updated directly by the app.
    Camera& camera() { return m_camera; }
    const Camera& camera() const { return m_camera; }

    ECSManager& ecs() { return m_ecs; }
    const ECSManager& ecs() const { return m_ecs; }

private:
    bool isAncestorOf(EntityIndex ancestor, EntityIndex node) const;

    ECSManager& m_ecs;
    std::unordered_map<EntityIndex, Transform> m_transforms;
    std::unordered_map<EntityIndex, HierarchyComponent> m_hierarchy;
    std::unordered_map<EntityIndex, std::string> m_names;
    Camera m_camera;
};

} // namespace ge
