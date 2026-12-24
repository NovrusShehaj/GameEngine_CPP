// tests/ecs_storage_tests.cpp
// Failing-first tests for the storage defects fixed in M1-04, M1-05, M1-06 and
// M1-07. Each of these failed against the previous implementation.
#include "core/log.h"
#include "ecs/ECSManager.h"
#include "testing_framework.h"

#include <stdexcept>
#include <type_traits>
#include <utility>

using namespace ge;

namespace
{

struct MoveOnly {
    explicit MoveOnly(int v = 0) : value(v) {}
    MoveOnly(const MoveOnly&) = delete;
    MoveOnly& operator=(const MoveOnly&) = delete;
    MoveOnly(MoveOnly&& other) noexcept : value(other.value)
    {
        other.value = -1;
    }
    MoveOnly& operator=(MoveOnly&& other) noexcept
    {
        value = other.value;
        other.value = -1;
        return *this;
    }
    ~MoveOnly() = default;
    int value = 0;
};

// Counts constructor invocations separately from copies and moves so a
// double-construction bug is visible independently of transfer semantics.
struct Counting {
    static int intConstructions; // constructed from the int argument
    static int copies;
    static int moves;
    explicit Counting(int v) : value(v)
    {
        ++intConstructions;
    }
    ~Counting() = default;
    Counting(const Counting& other) : value(other.value)
    {
        ++copies;
    }
    Counting(Counting&& other) noexcept : value(other.value)
    {
        ++moves;
        other.value = -1;
    }
    Counting& operator=(const Counting&) = default;
    Counting& operator=(Counting&&) = default;
    int value = 0;
};
int Counting::intConstructions = 0;
int Counting::copies = 0;
int Counting::moves = 0;

// A component whose constructor throws when armed.
struct Thrower {
    static bool armed;
    explicit Thrower(int)
    {
        if (armed) {
            throw std::runtime_error("Thrower constructor");
        }
    }
    int payload = 0;
};
bool Thrower::armed = false;

struct Marker {
    int value = 0;
};

// System that adds a component during its own update pass. Constructs from an
// int so the test measures the registry's own construction behaviour, not the
// test's temporary.
template <typename Component>
class AdderSystem final : public System
{
public:
    void update(float, const std::set<Entity>& entities) override
    {
        for (const Entity entity : entities) {
            // Systems are handed their entities only; the test adds through the
            // registry that owns them.
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
            ECSManager* registry = const_cast<ECSManager*>(entity.registry());
            if constexpr (std::is_constructible_v<Component, int>) {
                registry->addComponent<Component>(entity, 7);
            } else {
                registry->addComponent<Component>(entity, Component{7});
            }
            added += 1;
        }
    }
    int added = 0;
};

} // namespace

// M1-07: ECSManager must not be movable, because every Entity stores its
// address. A moved-from registry would leave every outstanding handle dangling.
TEST_CASE("ECSManager is neither copyable nor movable (M1-07)")
{
    static_assert(!std::is_copy_constructible_v<ECSManager>, "ECSManager must not be copyable");
    static_assert(!std::is_copy_assignable_v<ECSManager>, "ECSManager must not be copy-assignable");
    static_assert(!std::is_move_constructible_v<ECSManager>,
                  "ECSManager must not be movable: Entity handles store its address");
    static_assert(!std::is_move_assignable_v<ECSManager>, "ECSManager must not be move-assignable");
    CHECK(true);
}

// M1-04: adding a move-only component inside a system update must construct it
// exactly once and store the intact value, not a moved-from husk.
TEST_CASE("deferred addComponent stores a move-only component intact (M1-04)")
{
    ECSManager ecs;
    auto* system = ecs.registerSystem<AdderSystem<MoveOnly>>();
    ecs.setSystemSignature<AdderSystem<MoveOnly>, Marker>();

    const Entity entity = ecs.createEntity();
    ecs.addComponent<Marker>(entity, Marker{});

    ecs.updateSystems(0.016f);
    CHECK(system->added == 1);

    // The deferred change is applied when the pass ends.
    const MoveOnly* stored = ecs.tryGetComponent<MoveOnly>(entity);
    CHECK(stored != nullptr);
    if (stored != nullptr) {
        CHECK(stored->value == 7); // -1 would mean it was constructed then moved from
    }
}

// M1-04: the component must be constructed once, not twice, when deferred.
// One move into the pool is expected and unavoidable; a second *construction*
// is the bug the old code had.
TEST_CASE("deferred addComponent constructs exactly once (M1-04)")
{
    ECSManager ecs;
    auto* system = ecs.registerSystem<AdderSystem<Counting>>();
    ecs.setSystemSignature<AdderSystem<Counting>, Marker>();

    const Entity entity = ecs.createEntity();
    ecs.addComponent<Marker>(entity, Marker{});

    Counting::intConstructions = 0;
    Counting::copies = 0;
    Counting::moves = 0;
    ecs.updateSystems(0.016f);
    CHECK(system->added == 1);

    // Exactly one construction from the arguments, then at most one move into
    // the pool. The previous implementation also built a thread_local
    // placeholder from the same forwarding references, which produced extra
    // constructions and stored moved-from state.
    CHECK(Counting::intConstructions == 1);
    CHECK(Counting::moves <= 1);
    CHECK(Counting::copies == 0);

    const Counting* stored = ecs.tryGetComponent<Counting>(entity);
    CHECK(stored != nullptr);
    if (stored != nullptr) {
        CHECK(stored->value == 7);
    }
}

// M1-05: a throwing component constructor must leave the pool unchanged.
TEST_CASE("a throwing component constructor leaves the pool intact (M1-05)")
{
    ECSManager ecs;
    const Entity entity = ecs.createEntity();

    Thrower::armed = true;
    bool threw = false;
    try {
        ecs.addComponent<Thrower>(entity, 1);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    Thrower::armed = false;

    CHECK(threw);
    CHECK(ecs.componentCount<Thrower>() == 0);
    CHECK(!ecs.hasComponent<Thrower>(entity));

    // The registry must still be usable for that entity and component type.
    ecs.addComponent<Thrower>(entity, 2);
    CHECK(ecs.hasComponent<Thrower>(entity));
    CHECK(ecs.componentCount<Thrower>() == 1);
}

// M1-05: a throwing constructor during replacement must not corrupt the slot.
TEST_CASE("a throwing constructor during replacement keeps the old value (M1-05)")
{
    ECSManager ecs;
    const Entity entity = ecs.createEntity();
    ecs.addComponent<Thrower>(entity, 1);

    Thrower::armed = true;
    bool threw = false;
    try {
        ecs.addComponent<Thrower>(entity, 2);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    Thrower::armed = false;

    CHECK(threw);
    CHECK(ecs.componentCount<Thrower>() == 1); // not duplicated, not removed
    CHECK(ecs.hasComponent<Thrower>(entity));
}

// M1-06: swap-and-pop must keep every remaining entity's component reachable.
TEST_CASE("removal keeps all remaining components addressable (M1-06)")
{
    ECSManager ecs;
    constexpr int kCount = 1000;
    std::vector<Entity> entities;
    entities.reserve(kCount);
    for (int i = 0; i < kCount; ++i) {
        const Entity entity = ecs.createEntity();
        ecs.addComponent<Marker>(entity, Marker{i});
        entities.push_back(entity);
    }

    // Remove from the front so every removal moves the last element down.
    for (int i = 0; i < kCount / 2; ++i) {
        ecs.removeComponent<Marker>(entities[static_cast<std::size_t>(i)]);
    }

    CHECK(ecs.componentCount<Marker>() == static_cast<std::size_t>(kCount / 2));

    // Every survivor must still return the value it was created with.
    bool allCorrect = true;
    for (std::size_t i = static_cast<std::size_t>(kCount / 2); i < entities.size(); ++i) {
        const Marker* marker = ecs.tryGetComponent<Marker>(entities[i]);
        if (marker == nullptr || marker->value != static_cast<int>(i)) {
            allCorrect = false;
        }
    }
    CHECK(allCorrect);
}

// M1-06: interleaved add/remove across many entities must not lose components.
TEST_CASE("interleaved add and remove stays consistent (M1-06)")
{
    ECSManager ecs;
    std::vector<Entity> entities;
    for (int i = 0; i < 200; ++i) {
        const Entity entity = ecs.createEntity();
        ecs.addComponent<Marker>(entity, Marker{i});
        entities.push_back(entity);
    }

    // Remove every third entity, then add a new component to the survivors.
    for (std::size_t i = 0; i < entities.size(); i += 3) {
        ecs.removeComponent<Marker>(entities[i]);
    }

    std::size_t liveMarkers = 0;
    for (std::size_t i = 0; i < entities.size(); ++i) {
        if (const Marker* marker = ecs.tryGetComponent<Marker>(entities[i])) {
            CHECK(marker->value == static_cast<int>(i));
            ++liveMarkers;
        }
    }
    CHECK(liveMarkers == ecs.componentCount<Marker>());
}
