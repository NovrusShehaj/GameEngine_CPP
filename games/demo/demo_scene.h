// games/demo/demo_scene.h
// The demo's gameplay and draw maths. The demo and the tests both include this
// header, so the tests exercise the code the demo runs rather than a copy.
#pragma once

#include "core/Scene.h"
#include "core/Transform.h"
#include "ecs/ECSManager.h"
#include "ecs/System.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <set>

namespace demo
{

// Rotation speed is a component, so the system needs no side table. The
// previous demo kept a parallel std::unordered_map keyed by entity index, which
// also meant a recycled entity inherited a dead entity's speed.
struct Spin {
    float radiansPerSecond = 1.0f;
};

// Spins each entity about the world up axis by applying an incremental
// quaternion. Reading eulerAngles(), adding to the yaw and writing it back (the
// M2 version) stalled at a quarter turn, because glm::eulerAngles reports yaw
// only in [-pi/2, pi/2].
class SpinSystem final : public ge::System
{
public:
    void update(float deltaTime, const std::set<ge::Entity>& entities) override
    {
        for (const ge::Entity entity : entities) {
            ge::Transform* transform = m_ecs->tryGetComponent<ge::Transform>(entity);
            const Spin* spin = m_ecs->tryGetComponent<Spin>(entity);
            if (transform != nullptr && spin != nullptr) {
                const glm::quat step =
                    glm::angleAxis(spin->radiansPerSecond * deltaTime, glm::vec3(0.0f, 1.0f, 0.0f));
                transform->setRotation(step * transform->rotation());
            }
        }
    }

    void bind(ge::ECSManager* ecs)
    {
        m_ecs = ecs;
    }

private:
    ge::ECSManager* m_ecs = nullptr;
};

// Model matrix for drawing `entity` with Camera::viewProjectionMatrix(). That
// matrix is camera-relative (D-13): it holds the camera's orientation but not
// its position, which is subtracted here in double precision instead. Drawing
// with the absolute world matrix (the M2 version) rendered the scene as if the
// camera sat at the origin.
inline glm::mat4 modelMatrix(const ge::Scene& scene, ge::Entity entity)
{
    return scene.camera().relativeModelMatrix(scene.worldMatrix(entity),
                                              scene.worldPosition(entity));
}

} // namespace demo
