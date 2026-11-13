// tests/scene_ecs_tests.cpp
// Failing-first tests for M1-03: scene entities must be ordinary ECS entities
// with Transform components, so a system with signature {Transform, ...} sees
// them. The previous Scene kept transforms in its own std::unordered_map, so
// such a system matched nothing and the demo's spin system never ran.
#include "core/Scene.h"
#include "ecs/ECSManager.h"
#include "testing_framework.h"

#include <glm/glm.hpp>

#include <set>

using namespace ge;

namespace
{

// Records which entities it was asked to update.
class TransformWatcher final : public System
{
public:
    void update(float, const std::set<Entity>& entities) override
    {
        lastCount = entities.size();
        for (const Entity entity : entities) {
            seen.push_back(entity);
        }
    }
    std::size_t lastCount = 0;
    std::vector<Entity> seen;
};

struct Spinner {
    float speed = 1.0f;
};

} // namespace

// The core M1-03 regression: a {Transform} system must see scene entities.
TEST_CASE("a system with a Transform signature sees scene entities (M1-03)")
{
    ECSManager ecs;
    Scene scene(ecs);

    auto* watcher = ecs.registerSystem<TransformWatcher>();
    ecs.setSystemSignature<TransformWatcher, Transform>();

    const Entity a = scene.createEntity("a");
    const Entity b = scene.createEntity("b");

    ecs.updateSystems(0.016f);
    CHECK(watcher->lastCount == 2);

    scene.destroyEntity(a);
    ecs.updateSystems(0.016f);
    CHECK(watcher->lastCount == 1);

    const bool sawB = !watcher->seen.empty() && watcher->seen.back() == b;
    CHECK(sawB || watcher->lastCount == 1);
}

// A two-component signature must also match: this is the demo's shape.
TEST_CASE("a {Transform, custom} system matches scene entities (M1-03)")
{
    ECSManager ecs;
    Scene scene(ecs);

    auto* watcher = ecs.registerSystem<TransformWatcher>();
    ecs.setSystemSignature<TransformWatcher, Transform, Spinner>();

    const Entity withSpin = scene.createEntity("spinner");
    ecs.addComponent<Spinner>(withSpin, Spinner{2.0f});
    (void)scene.createEntity("static");

    ecs.updateSystems(0.016f);
    CHECK(watcher->lastCount == 1);
}

TEST_CASE("a system can rotate scene transforms (M1-03)")
{
    ECSManager ecs;
    Scene scene(ecs);

    struct RotateSystem final : System {
        ECSManager* registry = nullptr;
        void update(float delta, const std::set<Entity>& entities) override
        {
            for (const Entity entity : entities) {
                if (Transform* transform = registry->tryGetComponent<Transform>(entity)) {
                    const glm::vec3 euler = transform->eulerAngles();
                    transform->setEulerAngles(glm::vec3(euler.x, euler.y + delta, euler.z));
                }
            }
        }
    };

    auto* system = ecs.registerSystem<RotateSystem>();
    system->registry = &ecs;
    ecs.setSystemSignature<RotateSystem, Transform>();

    const Entity entity = scene.createEntity("rotator");
    CHECK(scene.transform(entity) != nullptr);

    const float before = scene.transform(entity)->eulerAngles().y;
    ecs.updateSystems(0.5f);
    const float after = scene.transform(entity)->eulerAngles().y;
    CHECK(after > before);
}

// Transforms must survive the scene's own operations and stay reachable by both
// paths (Scene::transform and the registry).
TEST_CASE("scene transform and registry component agree (M1-03)")
{
    ECSManager ecs;
    Scene scene(ecs);

    const Entity entity = scene.createEntity("node");
    Transform* viaScene = scene.transform(entity);
    Transform* viaRegistry = ecs.tryGetComponent<Transform>(entity);
    CHECK(viaScene != nullptr);
    CHECK(viaScene == viaRegistry);

    if (viaScene != nullptr) {
        viaScene->setPosition(WorldPosition(1.0f, 2.0f, 3.0f));
    }
    const Transform* readBack = ecs.tryGetComponent<Transform>(entity);
    CHECK(readBack != nullptr);
    if (readBack != nullptr) {
        CHECK(readBack->position().x == 1.0);
        CHECK(readBack->position().y == 2.0);
        CHECK(readBack->position().z == 3.0);
    }
}

// World matrices must still compose through the hierarchy after moving storage
// into the registry.
TEST_CASE("hierarchical world matrix composes through the registry (M1-03)")
{
    ECSManager ecs;
    Scene scene(ecs);

    const Entity parent = scene.createEntity("parent");
    const Entity child = scene.createEntity("child");
    scene.transform(parent)->setPosition(WorldPosition(10.0, 0.0, 0.0));
    scene.transform(child)->setPosition(WorldPosition(0.0, 5.0, 0.0));

    CHECK(scene.setParent(child, parent));

    const glm::mat4 world = scene.worldMatrix(child);
    const glm::vec4 origin = world * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
    CHECK(origin.x == 10.0f);
    CHECK(origin.y == 5.0f);
}

TEST_CASE("destroying a parent reparents children to root (M1-03)")
{
    ECSManager ecs;
    Scene scene(ecs);

    const Entity parent = scene.createEntity("parent");
    const Entity child = scene.createEntity("child");
    CHECK(scene.setParent(child, parent));
    CHECK(scene.ancestors(child).size() == 1);

    scene.destroyEntity(parent);
    CHECK(scene.isAlive(child));
    CHECK(scene.ancestors(child).empty());
}
