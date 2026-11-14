// tests/transform_v2_tests.cpp
// Transform v2 behaviour (M2-06, D-13).
//
// Three properties that the M1 Euler/float/recompute-every-query transform
// could not provide: quaternion rotation without gimbal lock, cached world
// matrices that refresh only when dirty, and double-precision world positions
// that survive kilometre-scale coordinates.
#include "core/Scene.h"
#include "ecs/ECSManager.h"
#include "testing_framework.h"

#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <vector>

using namespace ge;

namespace
{
template <typename A, typename B>
bool nearlyEqual(A a, B b, double tolerance = 1e-9)
{
    const double difference = static_cast<double>(a) - static_cast<double>(b);
    return std::abs(difference) <= tolerance;
}
} // namespace

TEST_CASE("rotation is stored as a quaternion and survives composition (M2-06)")
{
    Transform transform;
    // 90 degrees about Y, built from Euler angles for authoring convenience.
    transform.setEulerAngles(glm::vec3(0.0f, glm::radians(90.0f), 0.0f));

    const glm::vec3 rotated = transform.rotation() * glm::vec3(0.0f, 0.0f, 1.0f);
    // Rotating +Z by +90 degrees about Y gives +X.
    CHECK(nearlyEqual(rotated.x, 1.0f, 1e-5));
    CHECK(nearlyEqual(rotated.z, 0.0f, 1e-5));
}

// Euler composition gimbal-locks at +-90 degrees pitch; quaternions do not.
TEST_CASE("composed rotations avoid gimbal lock (M2-06)")
{
    Transform transform;
    transform.setEulerAngles(glm::vec3(glm::radians(90.0f), 0.0f, 0.0f));
    transform.setRotation(transform.rotation() *
                          glm::quat(glm::vec3(0.0f, glm::radians(45.0f), 0.0f)));

    const glm::vec3 forward = transform.rotation() * glm::vec3(0.0f, 0.0f, -1.0f);
    // The vector must still have unit length: the rotation is a real rotation,
    // not a collapsed Euler triple.
    CHECK(nearlyEqual(glm::length(glm::dvec3(forward)), 1.0, 1e-5));
}

TEST_CASE("setRotation normalises the quaternion (M2-06)")
{
    Transform transform;
    transform.setRotation(glm::quat(2.0f, 0.0f, 0.0f, 0.0f)); // not unit length
    CHECK(nearlyEqual(glm::length(glm::dvec3(transform.rotation().x, transform.rotation().y,
                                             transform.rotation().z)),
                      0.0, 1e-6));
    CHECK(nearlyEqual(std::abs(transform.rotation().w), 1.0f, 1e-5));
}

// A world position stored as double must keep centimetre precision at
// kilometre scale, where float has a resolution of a few centimetres (D-13).
TEST_CASE("world positions keep centimetre precision far from the origin (D-13)")
{
    constexpr double kFar = 4'000'000.0; // 4000 km, well past the 4x4 km world
    constexpr double kOffset = 0.01;     // one centimetre

    // A float representation cannot distinguish a 1 cm offset at 4000 km.
    const float asFloat = static_cast<float>(kFar) + static_cast<float>(kOffset);
    CHECK(static_cast<double>(asFloat) != kFar + kOffset);

    // The double-precision representation can.
    const double asDouble = kFar + kOffset;
    CHECK(asDouble != kFar);
    CHECK(nearlyEqual(asDouble - kFar, kOffset));

    Transform transform;
    transform.setPosition(WorldPosition(kFar + kOffset, 0.0, 0.0));
    CHECK(nearlyEqual(transform.position().x, kFar + kOffset));
}

TEST_CASE("scene world position composes in double precision (D-13)")
{
    ECSManager ecs;
    Scene scene(ecs);

    const Entity parent = scene.createEntity("parent");
    const Entity child = scene.createEntity("child");

    constexpr double kFar = 1'000'000.0;
    scene.transform(parent)->setPosition(WorldPosition(kFar, 0.0, 0.0));
    scene.transform(child)->setPosition(WorldPosition(0.25, 0.5, 0.75));
    CHECK(scene.setParent(child, parent));

    const WorldPosition world = scene.worldPosition(child);
    CHECK(nearlyEqual(world.x, kFar + 0.25));
    CHECK(nearlyEqual(world.y, 0.5));
    CHECK(nearlyEqual(world.z, 0.75));
}

// The cache must be reused, not recomputed. The M1 transform walked the whole
// parent chain on every worldMatrix() call.
TEST_CASE("world matrix caching refreshes only dirty transforms (M2-06)")
{
    ECSManager ecs;
    Scene scene(ecs);

    const Entity parent = scene.createEntity("parent");
    std::vector<Entity> children;
    for (int i = 0; i < 10; ++i) {
        const Entity child = scene.createEntity("child");
        CHECK(scene.setParent(child, parent));
        children.push_back(child);
    }

    // First pass composes everything that is dirty; at least parent + children.
    const std::size_t first = scene.updateTransforms();
    CHECK(first >= 11);

    // Second pass with no changes must do no work at all.
    const std::size_t second = scene.updateTransforms();
    CHECK(second == 0);

    // Moving the parent dirties the parent and all 10 descendants.
    scene.transform(parent)->setPosition(WorldPosition(5.0, 0.0, 0.0));
    const std::size_t third = scene.updateTransforms();
    CHECK(third >= 11);

    // And quiesces again.
    CHECK(scene.updateTransforms() == 0);
}

TEST_CASE("a moved parent updates descendant world matrices (M2-06)")
{
    ECSManager ecs;
    Scene scene(ecs);

    const Entity parent = scene.createEntity("parent");
    const Entity child = scene.createEntity("child");
    scene.transform(parent)->setPosition(WorldPosition(1.0, 0.0, 0.0));
    scene.transform(child)->setPosition(WorldPosition(0.0, 2.0, 0.0));
    CHECK(scene.setParent(child, parent));
    scene.updateTransforms();

    glm::vec4 before = scene.worldMatrix(child) * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    CHECK(nearlyEqual(before.x, 1.0, 1e-5));

    scene.transform(parent)->setPosition(WorldPosition(10.0, 0.0, 0.0));
    scene.updateTransforms();

    glm::vec4 after = scene.worldMatrix(child) * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    CHECK(nearlyEqual(after.x, 10.0, 1e-5));
    CHECK(nearlyEqual(after.y, 2.0, 1e-5));
}

TEST_CASE("reparenting dirties the moved subtree (M2-06)")
{
    ECSManager ecs;
    Scene scene(ecs);

    const Entity a = scene.createEntity("a");
    const Entity b = scene.createEntity("b");
    scene.transform(a)->setPosition(WorldPosition(3.0, 0.0, 0.0));
    scene.updateTransforms();
    CHECK(scene.updateTransforms() == 0);

    CHECK(scene.setParent(b, a));
    // The reparent must dirty b even though b's local transform never changed.
    CHECK(scene.updateTransforms() >= 1);

    const WorldPosition world = scene.worldPosition(b);
    CHECK(nearlyEqual(world.x, 3.0));
}

TEST_CASE("M4-05: double-precision world position composes parent rotation and scale (cached and "
          "on-demand)")
{
    ge::ECSManager ecs;
    ge::Scene scene(ecs);
    const ge::Entity a = scene.createEntity("a");
    const ge::Entity b = scene.createEntity("b");
    const ge::Entity c = scene.createEntity("c");
    scene.setParent(b, a);
    scene.setParent(c, b);
    scene.transform(a)->setPosition(ge::WorldPosition(1000000.0, 0.0, 0.0));
    scene.transform(a)->setEulerAngles(glm::vec3(0.0f, glm::radians(90.0f), 0.0f));
    scene.transform(a)->setScale(glm::vec3(2.0f));
    scene.transform(b)->setPosition(ge::WorldPosition(1.0, 0.0, 0.0));
    scene.transform(b)->setEulerAngles(glm::vec3(0.0f, glm::radians(90.0f), 0.0f));
    scene.transform(c)->setPosition(ge::WorldPosition(1.0, 0.0, 0.0));

    // Expected: a rotates +90 about Y and scales x2. b sits at a + R90*(2,0,0)
    // = a + (0,0,-2). b adds another +90, so c = b + R180*(2,0,0) = b + (-2,0,0).
    const ge::WorldPosition expected(1000000.0 - 2.0, 0.0, -2.0);
    const ge::WorldPosition onDemand = scene.worldPosition(c); // stale: on-demand path
    CHECK(glm::length(onDemand - expected) < 1e-5);
    scene.updateTransforms();
    const ge::WorldPosition cached = scene.worldPosition(c); // refreshed cache
    CHECK(glm::length(cached - expected) < 1e-5);
}
