// engine/src/scene/behaviours.cpp (M4-05)
#include "scene/behaviours.h"

#include "core/Transform.h"
#include "scene/components.h"

#include <glm/gtc/quaternion.hpp>

namespace ge::scene
{

std::size_t updateRotators(Scene& scene, double deltaSeconds)
{
    ECSManager& ecs = scene.ecs();
    std::size_t rotated = 0;
    for (std::size_t slot = 0; slot < ecs.capacity(); ++slot) {
        const Entity e = ecs.findEntity(static_cast<EntityIndex>(slot));
        if (!e.isValid()) {
            continue;
        }
        const auto* rot = ecs.tryGetComponent<RotatorComponent>(e);
        Transform* t = ecs.tryGetComponent<Transform>(e);
        if (rot == nullptr || t == nullptr) {
            continue;
        }
        const float len = glm::length(rot->axis);
        if (len <= 1e-6f) {
            continue;
        }
        const float angle = glm::radians(rot->degreesPerSecond) * static_cast<float>(deltaSeconds);
        t->setRotation(glm::normalize(t->rotation() * glm::angleAxis(angle, rot->axis / len)));
        ++rotated;
    }
    return rotated;
}

void stepBuiltinBehaviours(Scene& scene, double deltaSeconds)
{
    updateRotators(scene, deltaSeconds);
    scene.updateTransforms();
}

} // namespace ge::scene
