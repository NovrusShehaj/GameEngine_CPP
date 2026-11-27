// tests/demo_scene_tests.cpp
// The demo's spin system and draw matrices (games/demo/demo_scene.h), tested
// without a window. Both failed before their fixes: the spin stalled at a
// quarter turn, and the demo drew absolute model matrices with a
// camera-relative view-projection.
#include "demo_scene.h"

#include "core/Scene.h"
#include "ecs/ECSManager.h"
#include "testing_framework.h"

#include <glm/glm.hpp>

#include <cmath>

using namespace ge;

namespace
{

// Converts explicitly, so float operands do not trip -Wdouble-promotion.
template <typename A, typename B>
bool approx(A a, B b, double tolerance = 1e-5)
{
    return std::abs(static_cast<double>(a) - static_cast<double>(b)) <= tolerance;
}

} // namespace

TEST_CASE("the demo spin keeps turning past a quarter turn")
{
    ECSManager ecs;
    Scene scene(ecs);
    demo::SpinSystem* spin = ecs.registerSystem<demo::SpinSystem>();
    spin->bind(&ecs);
    ecs.setSystemSignature<demo::SpinSystem, Transform, demo::Spin>();

    const Entity entity = scene.createEntity("spinner");
    ecs.addComponent<demo::Spin>(entity, demo::Spin{1.0f});

    // 200 steps of 10 ms at 1 rad/s: two radians, well past pi/2.
    for (int i = 0; i < 200; ++i) {
        ecs.updateSystems(0.01f);
    }
    const glm::vec3 forward = scene.transform(entity)->rotation() * glm::vec3(0.0f, 0.0f, -1.0f);
    CHECK(approx(forward.x, -std::sin(2.0), 1e-3));
    CHECK(approx(forward.y, 0.0, 1e-4));
    CHECK(approx(forward.z, -std::cos(2.0), 1e-3));
}

TEST_CASE("the demo draws model matrices relative to the camera")
{
    ECSManager ecs;
    Scene scene(ecs);
    const Entity entity = scene.createEntity("spinner");
    scene.transform(entity)->setPosition(WorldPosition(2.0, 0.0, 0.0));
    scene.updateTransforms();

    Camera& camera = scene.camera();
    camera.setPosition(glm::dvec3(0.0, 1.5, 6.0));
    camera.setTarget(glm::dvec3(0.0, 0.0, 0.0));
    camera.setViewportSize(1280, 720);

    const glm::vec4 drawn =
        camera.viewProjectionMatrix() * demo::modelMatrix(scene, entity) * glm::vec4(0, 0, 0, 1);
    const glm::vec4 reference = camera.projectionMatrix() * camera.absoluteViewMatrix() *
                                scene.worldMatrix(entity) * glm::vec4(0, 0, 0, 1);
    CHECK(approx(drawn.x, reference.x, 1e-4) && approx(drawn.y, reference.y, 1e-4));
    CHECK(approx(drawn.z, reference.z, 1e-4) && approx(drawn.w, reference.w, 1e-4));

    // And it is on screen: in front of the camera and inside the frustum.
    CHECK(drawn.w > 0.0f);
    CHECK(std::abs(drawn.x / drawn.w) <= 1.0f && std::abs(drawn.y / drawn.w) <= 1.0f);
}
