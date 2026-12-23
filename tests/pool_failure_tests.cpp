// tests/pool_failure_tests.cpp
// ComponentPool::emplace when an allocation fails part-way through.
//
// This binary replaces the global allocation functions so a test can make a
// chosen allocation throw std::bad_alloc. It is its own executable so the
// replacement cannot affect any other suite.
#include "ecs/component_pool.h"
#include "testing_framework.h"

#include <cstdlib>
#include <new>
#include <vector>

namespace
{

// -1: allocations never fail. Otherwise, how many more allocations succeed
// before the next one throws.
long g_allocationsBeforeFailure = -1;

} // namespace

void* operator new(std::size_t size)
{
    if (g_allocationsBeforeFailure == 0) {
        g_allocationsBeforeFailure = -1;
        throw std::bad_alloc();
    }
    if (g_allocationsBeforeFailure > 0) {
        --g_allocationsBeforeFailure;
    }
    // A replacement operator new: raw malloc/free is the contract.
    // NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
    if (void* memory = std::malloc(size == 0 ? 1 : size)) {
        return memory;
    }
    throw std::bad_alloc();
}

void operator delete(void* memory) noexcept
{
    std::free(memory); // NOLINT(cppcoreguidelines-owning-memory): replacement operator delete
}

void operator delete(void* memory, std::size_t /*size*/) noexcept
{
    std::free(memory); // NOLINT(cppcoreguidelines-owning-memory): replacement operator delete
}

namespace
{

using ge::ComponentPool;
using ge::EntityIndex;

struct Health {
    int value = 0;
};

// The pool's parallel arrays agree: each slot's entity finds that slot, and
// every expected entity is present.
bool consistent(ComponentPool<Health>& pool, const std::vector<EntityIndex>& expected)
{
    if (pool.size() != expected.size()) {
        return false;
    }
    for (std::size_t slot = 0; slot < pool.size(); ++slot) {
        const EntityIndex index = pool.entityAt(slot);
        const Health* found = pool.find(index, 1);
        if (found != &pool.at(slot) || found->value != static_cast<int>(index)) {
            return false;
        }
    }
    for (const EntityIndex index : expected) {
        if (!pool.hasElement(index, 1)) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST_CASE("a pool insert that runs out of memory leaves the pool consistent")
{
    // Fail each allocation the insert makes, in turn: the dense arrays growing
    // and the lookup entry. Four elements first, so the fifth insert grows the
    // arrays. Stop once an insert completes without reaching the failure.
    for (long failAt = 0; failAt < 64; ++failAt) {
        ComponentPool<Health> pool;
        std::vector<EntityIndex> present;
        for (EntityIndex index = 0; index < 4; ++index) {
            pool.emplace(index, 1, Health{static_cast<int>(index)});
            present.push_back(index);
        }

        bool threw = false;
        g_allocationsBeforeFailure = failAt;
        try {
            pool.emplace(42, 1, Health{42});
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        g_allocationsBeforeFailure = -1;

        if (!threw) {
            present.push_back(42);
            CHECK(consistent(pool, present));
            CHECK(failAt > 0); // at least one failure point was exercised
            return;
        }
        CHECK(consistent(pool, present));
        CHECK(!pool.hasElement(42, 1));

        // The pool stays usable. A different entity is inserted, so a stale
        // entry left by the failed insert cannot pass for a correct one.
        pool.emplace(43, 1, Health{43});
        present.push_back(43);
        CHECK(consistent(pool, present));
    }
    CHECK(false); // the insert never completed
}
