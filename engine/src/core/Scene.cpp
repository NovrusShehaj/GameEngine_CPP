// engine/src/core/Scene.cpp (M1-03, M2-06)
#include "core/Scene.h"

#include <algorithm>

namespace ge
{

Entity Scene::createEntity(const std::string& name)
{
    const Entity entity = m_ecs.createEntity();
    m_ecs.addComponent<Transform>(entity);
    m_ecs.addComponent<Hierarchy>(entity);
    if (!name.empty()) {
        m_ecs.addComponent<Name>(entity, Name{name});
    }
    return entity;
}

void Scene::destroyEntity(Entity entity)
{
    if (!m_ecs.isAlive(entity)) {
        return;
    }
    const EntityIndex index = entity.index();

    if (Hierarchy* hierarchy = m_ecs.tryGetComponent<Hierarchy>(entity)) {
        // Reparent children to the root so they are not orphaned on an index
        // that a later entity will reuse. Their world transforms change, so
        // they are marked dirty.
        const std::vector<EntityIndex> children = hierarchy->children;
        for (EntityIndex child : children) {
            const Entity childHandle = m_ecs.findEntity(child);
            if (Hierarchy* childHierarchy = m_ecs.tryGetComponent<Hierarchy>(childHandle)) {
                childHierarchy->parent = kInvalidEntityIndex;
                if (Transform* childTransform = m_ecs.tryGetComponent<Transform>(childHandle)) {
                    childTransform->invalidateWorld();
                }
            }
        }

        if (hierarchy->parent != kInvalidEntityIndex) {
            const Entity parentHandle = m_ecs.findEntity(hierarchy->parent);
            if (Hierarchy* parentHierarchy = m_ecs.tryGetComponent<Hierarchy>(parentHandle)) {
                auto& siblings = parentHierarchy->children;
                siblings.erase(std::remove(siblings.begin(), siblings.end(), index),
                               siblings.end());
            }
        }
    }

    m_ecs.destroyEntity(entity);
}

bool Scene::setParent(Entity child, Entity parent)
{
    if (!m_ecs.isAlive(child)) {
        return false;
    }

    Hierarchy* childHierarchy = m_ecs.tryGetComponent<Hierarchy>(child);
    if (childHierarchy == nullptr) {
        return false;
    }

    const EntityIndex childIndex = child.index();
    EntityIndex parentIndex = kInvalidEntityIndex;
    if (parent.isValid() && m_ecs.isAlive(parent)) {
        parentIndex = parent.index();
    }

    if (parentIndex != kInvalidEntityIndex) {
        if (parentIndex == childIndex) {
            return false; // self-parenting
        }
        if (isAncestorOf(childIndex, parentIndex)) {
            return false; // would create a cycle
        }
    }

    if (childHierarchy->parent == parentIndex) {
        return true; // already correct
    }

    // Detach from the current parent.
    if (childHierarchy->parent != kInvalidEntityIndex) {
        const Entity oldParentHandle = m_ecs.findEntity(childHierarchy->parent);
        if (Hierarchy* oldParent = m_ecs.tryGetComponent<Hierarchy>(oldParentHandle)) {
            auto& siblings = oldParent->children;
            siblings.erase(std::remove(siblings.begin(), siblings.end(), childIndex),
                           siblings.end());
        }
    }

    childHierarchy->parent = parentIndex;
    if (parentIndex != kInvalidEntityIndex) {
        const Entity parentHandle = m_ecs.findEntity(parentIndex);
        Hierarchy* parentHierarchy = m_ecs.tryGetComponent<Hierarchy>(parentHandle);
        if (parentHierarchy == nullptr) {
            childHierarchy->parent = kInvalidEntityIndex;
            return false;
        }
        parentHierarchy->children.push_back(childIndex);
    }

    // A reparent changes this entity's world matrix and, through the version
    // check, every descendant's: bumping the version invalidates the whole
    // subtree without walking it.
    if (Transform* childTransform = m_ecs.tryGetComponent<Transform>(child)) {
        childTransform->invalidateWorld();
    }
    return true;
}

Transform* Scene::transform(Entity entity)
{
    return m_ecs.tryGetComponent<Transform>(entity);
}

const Transform* Scene::transform(Entity entity) const
{
    return m_ecs.tryGetComponent<Transform>(entity);
}

std::vector<EntityIndex> Scene::ancestors(Entity entity) const
{
    std::vector<EntityIndex> chain;
    if (!m_ecs.isAlive(entity)) {
        return chain;
    }
    const Hierarchy* hierarchy = m_ecs.tryGetComponent<Hierarchy>(entity);
    EntityIndex parent = hierarchy != nullptr ? hierarchy->parent : kInvalidEntityIndex;
    std::size_t guard = 0;
    const std::size_t limit = m_ecs.entityCount() + 1;
    while (parent != kInvalidEntityIndex && guard++ < limit) {
        chain.push_back(parent);
        const Entity handle = m_ecs.findEntity(parent);
        if (!handle.isValid()) {
            break;
        }
        const Hierarchy* parentHierarchy = m_ecs.tryGetComponent<Hierarchy>(handle);
        parent = parentHierarchy != nullptr ? parentHierarchy->parent : kInvalidEntityIndex;
    }
    return chain;
}

bool Scene::isStaleLocal(Entity entity) const
{
    const Transform* transform = m_ecs.tryGetComponent<Transform>(entity);
    if (transform == nullptr) {
        return false;
    }
    if (transform->isWorldDirty()) {
        return true;
    }

    // The parent may have changed without this transform being touched, so the
    // version it composed against is the authority (M2-06). This invalidates a
    // whole subtree in one comparison instead of walking descendants.
    const Hierarchy* hierarchy = m_ecs.tryGetComponent<Hierarchy>(entity);
    if (hierarchy == nullptr || hierarchy->parent == kInvalidEntityIndex) {
        return false;
    }
    const Entity parentHandle = m_ecs.findEntity(hierarchy->parent);
    const Transform* parentTransform = m_ecs.tryGetComponent<Transform>(parentHandle);
    if (parentTransform == nullptr) {
        return false;
    }
    return parentTransform->worldVersion() != transform->parentVersionUsed();
}

bool Scene::isStale(Entity entity) const
{
    Entity current = entity;
    std::size_t guard = 0;
    const std::size_t limit = m_ecs.entityCount() + 1;
    while (current.isValid() && guard++ < limit) {
        if (isStaleLocal(current)) {
            return true;
        }
        const Hierarchy* hierarchy = m_ecs.tryGetComponent<Hierarchy>(current);
        if (hierarchy == nullptr || hierarchy->parent == kInvalidEntityIndex) {
            return false;
        }
        current = m_ecs.findEntity(hierarchy->parent);
    }
    return false;
}

void Scene::refreshWorld(EntityIndex index)
{
    const Entity handle = m_ecs.findEntity(index);
    Transform* transform = m_ecs.tryGetComponent<Transform>(handle);
    if (transform == nullptr) {
        return;
    }

    const Hierarchy* hierarchy = m_ecs.tryGetComponent<Hierarchy>(handle);
    const EntityIndex parentIndex = hierarchy != nullptr ? hierarchy->parent : kInvalidEntityIndex;

    if (parentIndex == kInvalidEntityIndex) {
        transform->setWorld(transform->localMatrix(), transform->position(),
                            transform->worldVersion());
        return;
    }

    const Entity parentHandle = m_ecs.findEntity(parentIndex);
    const Transform* parentTransform = m_ecs.tryGetComponent<Transform>(parentHandle);
    if (parentTransform == nullptr) {
        transform->setWorld(transform->localMatrix(), transform->position(),
                            transform->worldVersion());
        return;
    }

    // Parents are refreshed before children, so the cached parent is current.
    const glm::mat4 world = parentTransform->worldMatrix() * transform->localMatrix();

    // World position in double precision: rotate the local offset by the
    // parent's orientation, then add the parent's double-precision world
    // position. Composing the float matrix and reading its translation column
    // would lose centimetres at kilometre-scale coordinates (D-13).
    //
    // The offset goes through the parent's *world* linear part (rotation and
    // scale of the whole chain). M4-05 fix: the M2-06 version used the parent's
    // local rotation and ignored scale, so grandchildren of rotated or scaled
    // parents had wrong double-precision positions.
    const WorldPosition localOffset = transform->position();
    const glm::dvec3 rotatedOffset =
        glm::dmat3(glm::mat3(parentTransform->worldMatrix())) * localOffset;

    transform->setWorld(world, parentTransform->worldPosition() + rotatedOffset,
                        parentTransform->worldVersion());
}

std::size_t Scene::updateTransforms()
{
    // Walk each hierarchy top-down, so a node is checked only after its parent
    // has been refreshed and a moved root updates its whole subtree in one call.
    // The M2-06 version collected the stale nodes before refreshing any of them;
    // a grandchild's parent had not been recomposed yet, so the grandchild was
    // missed until a later call. Entities whose parent link is dangling are
    // walked as roots, and the visited set keeps a malformed hierarchy from
    // being walked twice.
    const std::size_t limit = m_ecs.capacity();
    std::vector<bool> visited(limit, false);
    std::vector<EntityIndex> pending;
    std::size_t refreshed = 0;

    const auto walk = [&](EntityIndex root) {
        pending.push_back(root);
        while (!pending.empty()) {
            const EntityIndex index = pending.back();
            pending.pop_back();
            if (index >= limit || visited[index]) {
                continue;
            }
            const Entity handle = m_ecs.findEntity(index);
            if (!handle.isValid()) {
                continue;
            }
            visited[index] = true;
            if (isStaleLocal(handle)) {
                refreshWorld(index);
                ++refreshed;
            }
            if (const Hierarchy* hierarchy = m_ecs.tryGetComponent<Hierarchy>(handle)) {
                pending.insert(pending.end(), hierarchy->children.begin(),
                               hierarchy->children.end());
            }
        }
    };

    for (std::size_t slot = 0; slot < limit; ++slot) {
        const Entity handle = m_ecs.findEntity(static_cast<EntityIndex>(slot));
        if (!handle.isValid()) {
            continue;
        }
        const Hierarchy* hierarchy = m_ecs.tryGetComponent<Hierarchy>(handle);
        const bool hasLiveParent = hierarchy != nullptr &&
                                   hierarchy->parent != kInvalidEntityIndex &&
                                   m_ecs.findEntity(hierarchy->parent).isValid();
        if (!hasLiveParent) {
            walk(static_cast<EntityIndex>(slot));
        }
    }
    // A child missing from its parent's child list is not reachable from a
    // root; its parent has been visited by now, so it can be walked on its own.
    for (std::size_t slot = 0; slot < limit; ++slot) {
        if (!visited[slot] && m_ecs.findEntity(static_cast<EntityIndex>(slot)).isValid()) {
            walk(static_cast<EntityIndex>(slot));
        }
    }
    return refreshed;
}

glm::mat4 Scene::worldMatrix(Entity entity) const
{
    const Transform* transform = m_ecs.tryGetComponent<Transform>(entity);
    if (transform == nullptr) {
        return glm::mat4(1.0f);
    }
    if (!isStale(entity)) {
        return transform->worldMatrix();
    }

    // Compose on demand so a query is never stale between update passes.
    std::vector<const Transform*> chain;
    for (EntityIndex ancestorIndex : ancestors(entity)) {
        const Entity ancestorHandle = m_ecs.findEntity(ancestorIndex);
        if (const Transform* ancestorTransform = m_ecs.tryGetComponent<Transform>(ancestorHandle)) {
            chain.push_back(ancestorTransform);
        }
    }
    return transform->composeWorld(chain);
}

WorldPosition Scene::worldPosition(Entity entity) const
{
    const Transform* transform = m_ecs.tryGetComponent<Transform>(entity);
    if (transform == nullptr) {
        return WorldPosition{0.0, 0.0, 0.0};
    }
    if (!isStale(entity)) {
        return transform->worldPosition();
    }

    // Precision-preserving path: compose the chain root-first in double
    // precision without going through the float cache. Each ancestor rotates
    // and scales everything below it (M4-05 fix: the M2-06 version summed the
    // ancestors' positions and ignored their rotation and scale).
    std::vector<const Transform*> chain;
    for (EntityIndex ancestorIndex : ancestors(entity)) {
        const Entity ancestorHandle = m_ecs.findEntity(ancestorIndex);
        if (const Transform* ancestorTransform = m_ecs.tryGetComponent<Transform>(ancestorHandle)) {
            chain.push_back(ancestorTransform);
        }
    }
    WorldPosition total{0.0, 0.0, 0.0};
    glm::dquat rotation(1.0, 0.0, 0.0, 0.0);
    glm::dvec3 scale(1.0);
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        const Transform* t = *it;
        total += rotation * (scale * t->position());
        const glm::quat r = t->rotation();
        rotation = rotation * glm::dquat(static_cast<double>(r.w), static_cast<double>(r.x),
                                         static_cast<double>(r.y), static_cast<double>(r.z));
        scale *= glm::dvec3(t->scale());
    }
    total += rotation * (scale * transform->position());
    return total;
}

bool Scene::isAncestorOf(EntityIndex ancestor, EntityIndex node) const
{
    EntityIndex current = node;
    std::size_t guard = 0;
    const std::size_t limit = m_ecs.entityCount() + 1;
    while (current != kInvalidEntityIndex && guard++ < limit) {
        if (current == ancestor) {
            return true;
        }
        const Entity handle = m_ecs.findEntity(current);
        if (!handle.isValid()) {
            return false;
        }
        const Hierarchy* hierarchy = m_ecs.tryGetComponent<Hierarchy>(handle);
        current = hierarchy != nullptr ? hierarchy->parent : kInvalidEntityIndex;
    }
    return false;
}

} // namespace ge
