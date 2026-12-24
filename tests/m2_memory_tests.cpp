// tests/m2_memory_tests.cpp
// M2-03: tagged tracking, budgets, the leak report, and the linear and pool
// allocators.
#include "core/memory.h"
#include "testing_framework.h"

#include <cstdint>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace ge;

TEST_CASE("M2-03 tagged allocations are tracked per tag and the leak report counts them")
{
    const MemoryStats before = memory::stats(MemoryTag::Audio);
    const std::uint64_t leaksBefore = memory::reportLeaks();

    void* a = memory::allocate(MemoryTag::Audio, 1000);
    void* b = memory::allocate(MemoryTag::Audio, 24, 64);
    CHECK(reinterpret_cast<std::uintptr_t>(b) % 64 == 0);
    MemoryStats now = memory::stats(MemoryTag::Audio);
    CHECK(now.liveBytes == before.liveBytes + 1024);
    CHECK(now.liveBlocks == before.liveBlocks + 2);
    CHECK(now.peakBytes >= before.liveBytes + 1024);
    CHECK(memory::reportLeaks() == leaksBefore + 2);
    // Another tag is untouched.
    CHECK(memory::stats(MemoryTag::Net).liveBytes == 0);

    memory::deallocate(MemoryTag::Audio, a, 1000);
    memory::deallocate(MemoryTag::Audio, b, 24, 64);
    now = memory::stats(MemoryTag::Audio);
    CHECK(now.liveBytes == before.liveBytes);
    CHECK(now.liveBlocks == before.liveBlocks);
    CHECK(now.totalAllocations == before.totalAllocations + 2);
    CHECK(memory::reportLeaks() == leaksBefore);
}

TEST_CASE("M2-03 a budget counts the allocations that exceed it and does not fail them")
{
    memory::setBudget(MemoryTag::Physics, 4096);
    const std::uint64_t violationsBefore = memory::stats(MemoryTag::Physics).budgetViolations;
    void* small = memory::allocate(MemoryTag::Physics, 1024);
    CHECK(memory::stats(MemoryTag::Physics).budgetViolations == violationsBefore);
    void* big = memory::allocate(MemoryTag::Physics, 8192); // over budget, still succeeds
    CHECK(big != nullptr);
    CHECK(memory::stats(MemoryTag::Physics).budgetViolations == violationsBefore + 1);
    memory::deallocate(MemoryTag::Physics, big, 8192);
    memory::deallocate(MemoryTag::Physics, small, 1024);
    memory::setBudget(MemoryTag::Physics, 0);
    CHECK(memory::stats(MemoryTag::Physics).budgetBytes == 0);
}

TEST_CASE("M2-03 TagAllocator charges container storage to its tag, from several threads")
{
    const std::uint64_t before = memory::stats(MemoryTag::World).liveBytes;
    {
        std::vector<std::thread> threads;
        threads.reserve(4);
        for (int t = 0; t < 4; ++t) {
            threads.emplace_back([] {
                for (int round = 0; round < 200; ++round) {
                    std::vector<int, TagAllocator<int, MemoryTag::World>> values;
                    values.resize(1000, round);
                }
            });
        }
        std::vector<std::uint64_t, TagAllocator<std::uint64_t, MemoryTag::World>> held(512);
        CHECK(memory::stats(MemoryTag::World).liveBytes >= before + 512 * sizeof(std::uint64_t));
        for (std::thread& thread : threads) {
            thread.join();
        }
    }
    CHECK(memory::stats(MemoryTag::World).liveBytes == before);
}

TEST_CASE("M2-03 LinearAllocator aligns, refuses overflow, and resets")
{
    LinearAllocator frame(1024);
    CHECK(memory::stats(MemoryTag::Frame).liveBytes >= 1024);
    void* a = frame.allocate(10, 1);
    void* b = frame.allocate(8, 64);
    REQUIRE(a != nullptr);
    REQUIRE(b != nullptr);
    CHECK(reinterpret_cast<std::uintptr_t>(b) % 64 == 0);
    CHECK(b > a);
    CHECK(frame.allocate(2000) == nullptr); // larger than the block
    CHECK(frame.allocate(8, 3) == nullptr); // not a power of two
    CHECK(frame.allocateArray<double>(static_cast<std::size_t>(-1) / 4) == nullptr); // overflow
    const std::size_t used = frame.used();
    CHECK(used >= 18);
    float* floats = frame.allocateArray<float>(16);
    REQUIRE(floats != nullptr);
    floats[15] = 1.0f;

    frame.reset();
    CHECK(frame.used() == 0);
    CHECK(frame.highWaterMark() >= used + 16 * sizeof(float));
    CHECK(frame.allocate(1024, 1) != nullptr); // the whole block is available again
    CHECK(frame.allocate(1, 1) == nullptr);
}

namespace
{
struct Tracked {
    Tracked(const Tracked&) = delete;
    Tracked& operator=(const Tracked&) = delete;
    Tracked(Tracked&&) = delete;
    Tracked& operator=(Tracked&&) = delete;
    explicit Tracked(int v) : value(v)
    {
        ++live;
    }
    ~Tracked()
    {
        --live;
    }
    int value;
    static int live;
};
int Tracked::live = 0;

struct Throws {
    Throws()
    {
        throw std::runtime_error("no");
    }
};
} // namespace

TEST_CASE("M2-03 PoolAllocator reuses slots, keeps addresses stable, and survives a throwing ctor")
{
    const std::uint64_t before = memory::stats(MemoryTag::General).liveBytes;
    {
        PoolAllocator<Tracked> pool(4);
        std::vector<Tracked*> objects;
        objects.reserve(10);
        for (int i = 0; i < 10; ++i) {
            objects.push_back(pool.create(i));
        }
        CHECK(pool.liveCount() == 10);
        CHECK(pool.capacity() == 12); // three chunks of four
        CHECK(Tracked::live == 10);
        for (int i = 0; i < 10; ++i) {
            CHECK(objects[static_cast<std::size_t>(i)]->value == i); // nothing moved
        }
        Tracked* freed = objects[3];
        pool.destroy(freed);
        CHECK(Tracked::live == 9);
        Tracked* reused = pool.create(99);
        CHECK(reused == freed); // most recently freed slot is reused
        CHECK(pool.capacity() == 12);
        objects[3] = reused;
        for (Tracked* object : objects) {
            pool.destroy(object);
        }
        CHECK(pool.liveCount() == 0);
        CHECK(Tracked::live == 0);

        PoolAllocator<Throws> throwing(2);
        bool threw = false;
        try {
            (void)throwing.create();
        } catch (const std::runtime_error&) {
            threw = true;
        }
        CHECK(threw);
        CHECK(throwing.liveCount() == 0);
        CHECK(memory::stats(MemoryTag::General).liveBytes > before);
    }
    CHECK(memory::stats(MemoryTag::General).liveBytes == before);
}

TEST_CASE("M2-03 throwing constructors restore the pool free list")
{
    struct OverwritesSlot {
        void* value = nullptr; // overwrites the free-list link before throwing
        explicit OverwritesSlot(bool fail)
        {
            if (fail) {
                throw std::runtime_error("construction failed");
            }
        }
    };
    PoolAllocator<OverwritesSlot> pool(2);
    bool threw = false;
    try {
        (void)pool.create(true);
    } catch (const std::runtime_error&) {
        threw = true; // the constructor throws; the pool must survive it
    }
    CHECK(threw);
    auto* first = pool.create(false);
    auto* second = pool.create(false);
    CHECK(first != second);
    CHECK(pool.capacity() == 2);
    CHECK(pool.liveCount() == 2);
    pool.destroy(first);
    pool.destroy(second);
}

TEST_CASE("M2-03 pool chunk sizes cannot overflow their allocation")
{
    PoolAllocator<std::uint64_t> pool(static_cast<std::size_t>(-1));
    bool rejected = false;
    try {
        (void)pool.create(std::uint64_t{42});
    } catch (const std::bad_array_new_length&) {
        rejected = true;
    }
    CHECK(rejected);
    CHECK(pool.capacity() == 0);
    CHECK(pool.liveCount() == 0);
}
