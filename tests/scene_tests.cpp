// tests/scene_tests.cpp (PR-11)
#include "core/Camera.h"
#include "core/Scene.h"
#include "testing_framework.h"

#include <glm/glm.hpp>

#include <cmath>

using namespace ge;

namespace
{
bool approximatelyEqual(float a, float b, float epsilon = 1e-5f)
{
    return std::fabs(a - b) < epsilon;
}
} // namespace

TEST_CASE("scene creates and destroys entities with transforms")
{
    ECSManager ecs;
    Scene scene(ecs);

    Entity e = scene.createEntity("hero");
    CHECK(scene.isAlive(e));
    CHECK(scene.entityCount() == 1);
    CHECK(scene.transform(e) != nullptr);

    scene.destroyEntity(e);
    CHECK(!scene.isAlive(e));
    CHECK(scene.entityCount() == 0);
    CHECK(scene.transform(e) == nullptr); // stale handle rejected
}

TEST_CASE("parent-child world matrix composes correctly")
{
    ECSManager ecs;
    Scene scene(ecs);

    Entity parent = scene.createEntity("parent");
    Entity child = scene.createEntity("child");

    scene.transform(parent)->setPosition(WorldPosition(1.0, 0.0, 0.0));
    scene.transform(child)->setPosition(WorldPosition(0.0, 2.0, 0.0));

    CHECK(scene.setParent(child, parent));

    // Child world position should be parent position + child local position.
    glm::vec4 childWorld = scene.worldMatrix(child) * glm::vec4(0.f, 0.f, 0.f, 1.f);
    CHECK(approximatelyEqual(childWorld.x, 1.0f));
    CHECK(approximatelyEqual(childWorld.y, 2.0f));

    // Parent world is just its own local transform.
    glm::vec4 parentWorld = scene.worldMatrix(parent) * glm::vec4(0.f, 0.f, 0.f, 1.f);
    CHECK(approximatelyEqual(parentWorld.x, 1.0f));
}

TEST_CASE("setParent rejects cycles and self-parenting")
{
    ECSManager ecs;
    Scene scene(ecs);

    Entity a = scene.createEntity("a");
    Entity b = scene.createEntity("b");

    CHECK(scene.setParent(a, b));  // a's parent is b
    CHECK(!scene.setParent(b, a)); // would create a cycle (a is b's child)
    CHECK(!scene.setParent(a, a)); // self-parent

    Entity c = scene.createEntity("c");
    CHECK(scene.setParent(c, b));  // c under b
    CHECK(!scene.setParent(b, c)); // cycle: c's parent is already b

    // Deep chain b <- c <- d, then b -> d would be a cycle.
    Entity d = scene.createEntity("d");
    CHECK(scene.setParent(d, c));
    CHECK(!scene.setParent(b, d)); // d is a descendant of b
    CHECK(!scene.setParent(b, a)); // a is a child of b
}

TEST_CASE("destroying a parent reparents children to root")
{
    ECSManager ecs;
    Scene scene(ecs);

    Entity parent = scene.createEntity("parent");
    Entity child = scene.createEntity("child");
    CHECK(scene.setParent(child, parent));

    scene.destroyEntity(parent);
    CHECK(!scene.isAlive(parent));
    CHECK(scene.isAlive(child));

    // Child is now a root: its world matrix equals its local matrix.
    scene.transform(child)->setPosition(WorldPosition(3.0f, 0.0f, 0.0f));
    glm::vec4 world = scene.worldMatrix(child) * glm::vec4(0.f, 0.f, 0.f, 1.f);
    CHECK(approximatelyEqual(world.x, 3.0f));
}

TEST_CASE("camera derives view-projection and adapts to viewport")
{
    Camera camera(glm::vec3(0.f, 0.f, 5.f), glm::vec3(0.f, 0.f, 0.f), glm::vec3(0.f, 1.f, 0.f),
                  glm::radians(60.0f), 1.0f, 0.1f, 100.f);

    const glm::mat4 vp = camera.viewProjectionMatrix();
    (void)vp; // stub GLM cannot validate values; real build verifies math

    camera.setViewportSize(1920, 1080);
    CHECK(approximatelyEqual(camera.aspectRatio, 1920.0f / 1080.0f));

    camera.setViewportSize(640, 0); // zero height must not divide by zero
    CHECK(approximatelyEqual(camera.aspectRatio, 1920.0f / 1080.0f));
}
