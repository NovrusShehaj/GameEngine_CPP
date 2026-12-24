// tests/m2_ecs_v2_tests.cpp
// ECS v2 (M2-05): growable counts, paged sparse-set pools, views, command
// buffers and the access-set scheduler.
#include "core/job_system.h"
#include "ecs/ECSManager.h"
#include "ecs/command_buffer.h"
#include "ecs/scheduler.h"
#include "testing_framework.h"

#include <atomic>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

using namespace ge;

namespace
{
struct Position {
    float x = 0.0f;
};
struct Velocity {
    float x = 0.0f;
};
struct Health {
    int value = 0;
};
struct Tag {
};
// The component, or a test failure: never a null dereference (which GCC's
// -Wnull-dereference rejects in Release, where tryGetComponent inlines).
template <typename T>
T& component(ECSManager& ecs, Entity e)
{
    T* found = ecs.tryGetComponent<T>(e);
    REQUIRE(found != nullptr);
    return *found;
}

// 80 distinct component types: more than the 64 the v1 bitset allowed.
template <int N>
struct Numbered {
    int value = N;
};

template <int... Ns>
int addNumbered(ECSManager& ecs, Entity e, std::integer_sequence<int, Ns...>)
{
    (ecs.addComponent<Numbered<Ns>>(e), ...);
    int sum = 0;
    ((sum += component<Numbered<Ns>>(ecs, e).value), ...);
    return sum;
}
} // namespace

TEST_CASE("M2-05 more than 64 component types can be used at once")
{
    ECSManager ecs;
    const Entity e = ecs.createEntity();
    const int sum = addNumbered(ecs, e, std::make_integer_sequence<int, 80>{});
    CHECK(sum == 79 * 80 / 2);
    CHECK(componentTypeCount() >= 80);
    CHECK(ecs.hasComponent<Numbered<79>>(e));
    ecs.removeComponent<Numbered<79>>(e);
    CHECK(!ecs.hasComponent<Numbered<79>>(e));
    CHECK(ecs.hasComponent<Numbered<0>>(e));
}

TEST_CASE("M2-05 paged pools: sparse entity ranges, removal and slot reuse")
{
    ECSManager ecs;
    std::vector<Entity> all;
    all.reserve(20000);
    for (int i = 0; i < 20000; ++i) {
        all.push_back(ecs.createEntity());
    }
    // Components only on entities far apart: pages in between stay unallocated.
    ecs.addComponent<Health>(all[3]).value = 3;
    ecs.addComponent<Health>(all[9000]).value = 9000;
    ecs.addComponent<Health>(all[19999]).value = 19999;
    CHECK(ecs.componentCount<Health>() == 3);
    CHECK(component<Health>(ecs, all[9000]).value == 9000);
    CHECK(ecs.tryGetComponent<Health>(all[4]) == nullptr);

    ecs.removeComponent<Health>(all[3]); // swap-and-pop moves the last one
    CHECK(ecs.tryGetComponent<Health>(all[3]) == nullptr);
    CHECK(component<Health>(ecs, all[19999]).value == 19999);
    CHECK(component<Health>(ecs, all[9000]).value == 9000);

    // A destroyed entity's slot is reused; the stale handle sees nothing.
    ecs.destroyEntity(all[9000]);
    CHECK(ecs.componentCount<Health>() == 1);
    Entity reused;
    for (int i = 0; i < 20000 && reused.index() != all[9000].index(); ++i) {
        reused = ecs.createEntity();
    }
    CHECK(reused.index() == all[9000].index());
    CHECK(reused.generation() != all[9000].generation());
    CHECK(ecs.tryGetComponent<Health>(reused) == nullptr);
    CHECK(ecs.tryGetComponent<Health>(all[9000]) == nullptr);
}

TEST_CASE("M2-05 view visits exactly the entities with every component")
{
    ECSManager ecs;
    std::set<EntityIndex> expected;
    for (int i = 0; i < 1000; ++i) {
        const Entity e = ecs.createEntity();
        if (i % 2 == 0) {
            ecs.addComponent<Position>(e).x = static_cast<float>(i);
        }
        if (i % 3 == 0) {
            ecs.addComponent<Velocity>(e).x = 1.0f;
        }
        if (i % 5 == 0) {
            ecs.addComponent<Health>(e).value = i;
        }
        if (i % 30 == 0) {
            expected.insert(e.index());
        }
    }
    std::set<EntityIndex> seen;
    ecs.view<Position, const Velocity, Health>().each(
        [&](Entity e, Position& p, const Velocity& v, Health& h) {
            CHECK(ecs.isAlive(e));
            CHECK(static_cast<int>(p.x) == h.value);
            p.x += v.x;
            seen.insert(e.index());
        });
    CHECK(seen == expected);
    CHECK((ecs.view<Position, Velocity, Health>().sizeHint() == 200)); // Health is smallest

    // The write through the view is visible, and the entity-less form works.
    int count = 0;
    float sum = 0.0f;
    ecs.view<const Position>().each([&](const Position& p) {
        ++count;
        sum += p.x;
    });
    CHECK(count == 500);
    CHECK(sum == 249500.0f + static_cast<float>(expected.size()));

    // A type nobody has yields an empty view, not a crash.
    int none = 0;
    ecs.view<Position, Tag>().each([&](Position&, Tag&) { ++none; });
    CHECK(none == 0);
    CHECK(ecs.view<Tag>().sizeHint() == 0);
}

TEST_CASE("M2-05 command buffer applies structural changes in order at playback")
{
    ECSManager ecs;
    const Entity a = ecs.createEntity();
    const Entity b = ecs.createEntity();
    ecs.addComponent<Health>(a).value = 0;
    ecs.addComponent<Health>(b).value = 5;

    CommandBuffer commands;
    ecs.view<Health>().each([&](Entity e, Health& h) {
        if (h.value <= 0) {
            commands.destroy(e);
        } else {
            commands.add<Position>(e);
            commands.remove<Health>(e);
        }
    });
    const CommandBuffer::Pending spawned = commands.create();
    commands.add<Velocity>(spawned, Velocity{7.0f});
    commands.add<Position>(a, Position{1.0f}); // a is destroyed first: skipped

    // Nothing has happened yet.
    CHECK(commands.size() == 6);
    CHECK(ecs.isAlive(a));
    CHECK(ecs.hasComponent<Health>(b));
    CHECK(ecs.entityCount() == 2);

    const std::vector<Entity> created = commands.playback(ecs);
    CHECK(commands.empty());
    CHECK(!ecs.isAlive(a));
    CHECK(ecs.hasComponent<Position>(b));
    CHECK(!ecs.hasComponent<Health>(b));
    REQUIRE(created.size() == 1);
    CHECK(ecs.isAlive(created[0]));
    CHECK(component<Velocity>(ecs, created[0]).x == 7.0f);
    CHECK(ecs.componentCount<Position>() == 1);
}

TEST_CASE("M2-05 scheduler stages follow the declared read/write sets")
{
    SystemScheduler scheduler;
    const auto nothing = [](ECSManager&, CommandBuffer&, float) {};
    scheduler.add("move", SystemAccess().write<Position>().read<Velocity>(), nothing);
    scheduler.add("regen", SystemAccess().write<Health>(), nothing);     // no conflict
    scheduler.add("readPos", SystemAccess().read<Position>(), nothing);  // after move
    scheduler.add("readPos2", SystemAccess().read<Position>(), nothing); // with readPos
    scheduler.add("damage", SystemAccess().write<Health>().read<Position>(), nothing);
    scheduler.add("io", SystemAccess().exclusive(), nothing);
    scheduler.add("late", SystemAccess().read<Velocity>(), nothing);

    const auto stages = scheduler.stages();
    REQUIRE(stages.size() == 4);
    CHECK(stages[0] == std::vector<std::string>({"move", "regen"}));
    CHECK(stages[1] == std::vector<std::string>({"readPos", "readPos2", "damage"}));
    CHECK(stages[2] == std::vector<std::string>({"io"}));
    CHECK(stages[3] == std::vector<std::string>({"late"}));
}

TEST_CASE("M2-05 scheduler runs a stage in parallel and gives the serial result")
{
    constexpr int kEntities = 20000;
    const auto build = [](ECSManager& ecs) {
        for (int i = 0; i < kEntities; ++i) {
            const Entity e = ecs.createEntity();
            ecs.addComponent<Position>(e).x = static_cast<float>(i);
            ecs.addComponent<Velocity>(e).x = 2.0f;
            ecs.addComponent<Health>(e).value = i % 7;
        }
    };
    const auto makeScheduler = [](std::atomic<int>& peak) {
        auto active = std::make_shared<std::atomic<int>>(0);
        const auto track = [active, &peak] {
            const int now = active->fetch_add(1) + 1;
            int seen = peak.load();
            while (now > seen && !peak.compare_exchange_weak(seen, now)) {
            }
        };
        SystemScheduler s;
        s.add("move", SystemAccess().write<Position>().read<Velocity>(),
              [track, active](ECSManager& ecs, CommandBuffer&, float dt) {
                  track();
                  ecs.view<Position, const Velocity>().each(
                      [dt](Position& p, const Velocity& v) { p.x += v.x * dt; });
                  active->fetch_sub(1);
              });
        s.add("reap", SystemAccess().write<Health>(),
              [track, active](ECSManager& ecs, CommandBuffer& commands, float) {
                  track();
                  ecs.view<Health>().each([&](Entity e, Health& h) {
                      if (--h.value < 0) {
                          commands.destroy(e);
                      }
                  });
                  active->fetch_sub(1);
              });
        s.add("count", SystemAccess().read<Position>().read<Health>(),
              [](ECSManager& ecs, CommandBuffer& commands, float) {
                  if (ecs.view<const Position, const Health>().sizeHint() > 0) {
                      commands.create();
                  }
              });
        return s;
    };
    const auto digest = [](ECSManager& ecs) {
        double sum = 0.0;
        ecs.view<const Position, const Health>().each([&](const Position& p, const Health& h) {
            sum += static_cast<double>(p.x) * static_cast<double>(h.value + 1);
        });
        return std::pair<std::size_t, double>(ecs.entityCount(), sum);
    };

    ECSManager serial;
    build(serial);
    std::atomic<int> serialPeak{0};
    SystemScheduler serialScheduler = makeScheduler(serialPeak);
    for (int frame = 0; frame < 5; ++frame) {
        serialScheduler.run(serial, nullptr, 0.5f);
    }

    ECSManager parallel;
    build(parallel);
    JobSystem jobs(3);
    std::atomic<int> parallelPeak{0};
    SystemScheduler parallelScheduler = makeScheduler(parallelPeak);
    for (int frame = 0; frame < 5; ++frame) {
        parallelScheduler.run(parallel, &jobs, 0.5f);
    }

    CHECK(serialPeak.load() == 1);
    CHECK(digest(serial) == digest(parallel));
    CHECK(serial.entityCount() < static_cast<std::size_t>(kEntities)); // reaping happened
    CHECK(!parallel.structureLocked());
}

TEST_CASE("M2-05 scheduler rethrows a system's exception and drops that stage's commands")
{
    ECSManager ecs;
    const Entity e = ecs.createEntity();
    SystemScheduler scheduler;
    scheduler.add("bad", SystemAccess().write<Health>(),
                  [e](ECSManager&, CommandBuffer& commands, float) {
                      commands.destroy(e);
                      throw std::runtime_error("boom");
                  });
    bool ran = false;
    scheduler.add("after", SystemAccess().write<Health>(),
                  [&ran](ECSManager&, CommandBuffer&, float) { ran = true; });
    bool threw = false;
    try {
        scheduler.run(ecs, nullptr, 0.0f);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(!ran);
    CHECK(ecs.isAlive(e));
    CHECK(!ecs.structureLocked());
}

TEST_CASE("M2-05 scheduler can run inside a one-worker pool task")
{
    ECSManager ecs;
    const Entity e = ecs.createEntity();
    ecs.addComponent<Position>(e);
    ecs.addComponent<Health>(e);
    SystemScheduler scheduler;
    scheduler.add("move", SystemAccess().write<Position>(),
                  [e](ECSManager& world, CommandBuffer&, float) {
                      if (auto* position = world.tryGetComponent<Position>(e)) {
                          position->x = 3.0f;
                      }
                  });
    scheduler.add("heal", SystemAccess().write<Health>(),
                  [e](ECSManager& world, CommandBuffer&, float) {
                      if (auto* health = world.tryGetComponent<Health>(e)) {
                          health->value = 9;
                      }
                  });
    JobSystem jobs(1);
    jobs.enqueue([&] { scheduler.run(ecs, &jobs, 0.1f); });
    jobs.waitIdle();
    CHECK(component<Position>(ecs, e).x == 3.0f);
    CHECK(component<Health>(ecs, e).value == 9);
    CHECK(!ecs.structureLocked());
}
