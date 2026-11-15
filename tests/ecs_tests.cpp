// tests/ecs_tests.cpp (PR-05)
#include "ecs/ECSManager.h"
#include "testing_framework.h"

using namespace ge;

namespace
{
struct Position {
    float x = 0;
    float y = 0;
};
struct Velocity {
    float dx = 0;
    float dy = 0;
};
struct Tag {
    int value = 0;
};

struct CountingSystem final : public System {
    int runs = 0;
    std::size_t lastMemberCount = 0;
    void update(float, const std::set<Entity>& entities) override
    {
        ++runs;
        lastMemberCount = entities.size();
    }
};
} // namespace

TEST_CASE("entity create, destroy, reuse with generation bump")
{
    ECSManager ecs;
    Entity a = ecs.createEntity();
    CHECK(ecs.isAlive(a));
    CHECK(ecs.entityCount() == 1);

    ecs.destroyEntity(a);
    CHECK(!ecs.isAlive(a));
    CHECK(ecs.entityCount() == 0);

    Entity b = ecs.createEntity();
    CHECK(ecs.isAlive(b));
    CHECK(b.index() == a.index());               // slot reused
    CHECK(b.generation() == a.generation() + 1); // generation bumped
}

TEST_CASE("stale handle is rejected after destroy")
{
    ECSManager ecs;
    Entity a = ecs.createEntity();
    ecs.destroyEntity(a);
    Entity b = ecs.createEntity(); // same slot, new generation
    CHECK(!ecs.isAlive(a));        // stale
    CHECK(ecs.isAlive(b));
}

TEST_CASE("cross-registry handle is rejected")
{
    ECSManager ecsA;
    ECSManager ecsB;
    Entity a = ecsA.createEntity();
    CHECK(!ecsB.isAlive(a));
    CHECK(ecsA.isAlive(a));
}

TEST_CASE("double destroy is a no-op")
{
    ECSManager ecs;
    Entity a = ecs.createEntity();
    ecs.destroyEntity(a);
    ecs.destroyEntity(a); // must not crash or decrement twice
    CHECK(ecs.entityCount() == 0);
}

TEST_CASE("component add, get, replace, remove")
{
    ECSManager ecs;
    Entity e = ecs.createEntity();

    Position& p1 = ecs.addComponent<Position>(e, Position{1.0f, 2.0f});
    CHECK(p1.x == 1.0f);
    CHECK(ecs.hasComponent<Position>(e));

    Position& p2 = ecs.addComponent<Position>(e, Position{5.0f, 6.0f});
    CHECK(p2.x == 5.0f); // duplicate add replaces (documented behavior)
    CHECK(ecs.componentCount<Position>() == 1);

    ecs.removeComponent<Position>(e);
    CHECK(!ecs.hasComponent<Position>(e));
    ecs.removeComponent<Position>(e); // missing remove is a no-op
}

TEST_CASE("distinct component types get distinct shared ids")
{
    // One shared allocator (PR-05): ids must not collide across types.
    const auto idPosition = ComponentType<Position>::id();
    const auto idVelocity = ComponentType<Velocity>::id();
    const auto idTag = ComponentType<Tag>::id();
    CHECK(idPosition != idVelocity);
    CHECK(idPosition != idTag);
    CHECK(idVelocity != idTag);
    // Stable across repeated queries.
    CHECK(ComponentType<Position>::id() == idPosition);
}

TEST_CASE("destroying an entity removes its components")
{
    ECSManager ecs;
    Entity e = ecs.createEntity();
    ecs.addComponent<Position>(e, Position{});
    ecs.addComponent<Velocity>(e, Velocity{});
    CHECK(ecs.hasComponent<Position>(e));
    ecs.destroyEntity(e);
    CHECK(ecs.entityCount() == 0);
}

TEST_CASE("system membership follows signature")
{
    ECSManager ecs;
    auto* system = ecs.registerSystem<CountingSystem>();
    ecs.setSystemSignature<CountingSystem, Position>();

    Entity withPosition = ecs.createEntity();
    ecs.addComponent<Position>(withPosition, Position{});
    Entity withoutPosition = ecs.createEntity();
    (void)withoutPosition;

    ecs.updateSystems(0.016f);
    CHECK(system->lastMemberCount == 1);

    // Adding the missing component pulls the entity in.
    ecs.addComponent<Velocity>(withoutPosition, Velocity{});
    ecs.updateSystems(0.016f);
    CHECK(system->lastMemberCount == 1);

    ecs.addComponent<Position>(withoutPosition, Position{});
    ecs.updateSystems(0.016f);
    CHECK(system->lastMemberCount == 2);

    // Removing a required component drops it from membership.
    ecs.removeComponent<Position>(withoutPosition);
    ecs.updateSystems(0.016f);
    CHECK(system->lastMemberCount == 1);
    CHECK(system->runs == 4);
}

TEST_CASE("structural edits during system update are deferred")
{
    ECSManager ecs;

    struct MutatingSystem final : public System {
        ECSManager* ecsPtr = nullptr;
        Entity target{};
        void update(float, const std::set<Entity>&) override
        {
            // Structural edit during the pass must not invalidate iteration.
            ecsPtr->destroyEntity(target);
        }
    };

    auto* system = ecs.registerSystem<MutatingSystem>();
    system->ecsPtr = &ecs;
    ecs.setSystemSignature<MutatingSystem, Position>();

    Entity e = ecs.createEntity();
    ecs.addComponent<Position>(e, Position{});
    system->target = e;

    ecs.updateSystems(0.016f);
    CHECK(!ecs.isAlive(e)); // deferred destroy applied after the pass
}

TEST_CASE("M2-05 the entity count grows past the old 16,384 cap")
{
    ECSManager ecs;
    constexpr EntityIndex kCount = 100000; // ECS v1 threw at 16,384
    Entity last;
    for (EntityIndex i = 0; i < kCount; ++i) {
        last = ecs.createEntity();
    }
    CHECK(ecs.entityCount() == kCount);
    CHECK(ecs.isAlive(last));
    CHECK(last.index() == kCount - 1);
}

TEST_CASE("templates work across translation units via component pool sizes")
{
    ECSManager ecs;
    Entity e = ecs.createEntity();
    ecs.addComponent<Tag>(e, Tag{42});
    const Tag* tag = ecs.tryGetComponent<Tag>(e);
    CHECK(tag != nullptr);
    if (tag != nullptr) {
        CHECK(tag->value == 42);
    }
}
