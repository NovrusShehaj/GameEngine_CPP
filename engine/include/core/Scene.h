// engine/include/core/Scene.h
// Scene: a thin layer over the registry, plus the transform hierarchy update.
//
// Entities, Transforms, hierarchy links and names are ordinary ECS components,
// so a system registered with signature {Transform} sees exactly the entities
// the scene created.
//
// World matrices are cached on the Transform and refreshed by updateTransforms()
// (M2-06). The pass walks dirty entities only and propagates to descendants, so
// a frame where nothing moved costs one dirty-bit check per transform instead of
// a full parent-chain composition per query.
#pragma once

#include "core/Camera.h"
#include "core/Transform.h"
#include "ecs/ECSManager.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <string>
#include <vector>

namespace ge
{

class Scene
{
public:
    explicit Scene(ECSManager& ecs) : m_ecs(ecs) {}

    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;
    Scene(Scene&&) = delete;
    Scene& operator=(Scene&&) = delete;

    // Creates an entity with Transform and Hierarchy components.
    Entity createEntity(const std::string& name = "");

    // Destroys the entity and reparents its children to the scene root.
    void destroyEntity(Entity entity);

    // Sets `child`'s parent to `parent`. A stale/invalid parent makes the child
    // a root. Returns false and changes nothing on a cycle (including
    // self-parenting).
    bool setParent(Entity child, Entity parent);

    bool isAlive(Entity entity) const
    {
        return m_ecs.isAlive(entity);
    }
    std::size_t entityCount() const
    {
        return m_ecs.entityCount();
    }

    Transform* transform(Entity entity);
    const Transform* transform(Entity entity) const;

    // Ancestors of `entity`, immediate parent first.
    std::vector<EntityIndex> ancestors(Entity entity) const;

    // Refreshes cached world matrices for dirty roots and their descendants.
    // Idempotent; safe to call every frame. Returns the number of transforms
    // recomposed, which the benchmark uses.
    std::size_t updateTransforms();

    // Cached world matrix. If the entity is dirty and updateTransforms() has not
    // run, this composes the chain immediately so a query is never stale.
    glm::mat4 worldMatrix(Entity entity) const;

    // Cached world-space position in double precision (D-13).
    WorldPosition worldPosition(Entity entity) const;

    Camera& camera()
    {
        return m_camera;
    }
    const Camera& camera() const
    {
        return m_camera;
    }

    ECSManager& ecs()
    {
        return m_ecs;
    }
    const ECSManager& ecs() const
    {
        return m_ecs;
    }

private:
    bool isAncestorOf(EntityIndex ancestor, EntityIndex node) const;
    // True when this entity's cached world state no longer matches its local
    // data or its parent's version (M2-06). This checks one link only, which is
    // enough once the parent is current: updateTransforms() walks parents first.
    bool isStaleLocal(Entity entity) const;
    // True when the cached world state is out of date anywhere on the chain to
    // the root. Queries between update passes use this, so moving a root is
    // seen by its grandchildren before the next updateTransforms().
    bool isStale(Entity entity) const;
    // Recomputes one entity's world matrix from its parent's cached value.
    void refreshWorld(EntityIndex index);

    ECSManager& m_ecs;
    Camera m_camera;
};

} // namespace ge
