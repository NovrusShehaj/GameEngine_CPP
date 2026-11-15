// engine/include/core/memory.h
// M2-03: tagged, tracked allocation, plus the two special-purpose allocators
// engine systems want: a linear (frame) allocator and a fixed-size pool.
//
//  - memory::allocate/deallocate: a general allocator that charges every
//    block to a MemoryTag. Per tag it tracks live bytes, the peak, and the
//    number of live blocks, and compares live bytes with an optional budget.
//  - TagAllocator<T, Tag>: the same for standard containers.
//  - LinearAllocator: bump allocation from one block, freed all at once with
//    reset(). For per-frame scratch data.
//  - PoolAllocator<T>: fixed-size objects from chunks, O(1) create/destroy,
//    stable addresses.
//  - memory::reportLeaks(): logs every tag that still has live blocks and
//    returns their count; call it at shutdown.
//
// All statistics are atomic: allocation from any thread is safe. Pure core:
// no GL or GLFW.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>

namespace ge
{

enum class MemoryTag : std::uint8_t {
    General,
    Ecs,
    Render,
    Assets,
    Physics,
    Audio,
    Net,
    World,
    Scripting,
    Frame,
    Count
};

const char* memoryTagName(MemoryTag tag);

struct MemoryStats {
    std::uint64_t liveBytes = 0;
    std::uint64_t peakBytes = 0;
    std::uint64_t liveBlocks = 0;
    std::uint64_t totalAllocations = 0;
    std::uint64_t budgetBytes = 0;      // 0 = no budget
    std::uint64_t budgetViolations = 0; // allocations that left the tag over budget
};

namespace memory
{

// Never returns nullptr: throws std::bad_alloc. `alignment` must be a power
// of two. Pass the same size and alignment to deallocate.
void* allocate(MemoryTag tag, std::size_t size, std::size_t alignment = alignof(std::max_align_t));
void deallocate(MemoryTag tag, void* pointer, std::size_t size,
                std::size_t alignment = alignof(std::max_align_t)) noexcept;

MemoryStats stats(MemoryTag tag);

// An allocation that takes a tag's live bytes over its budget still
// succeeds; it is counted and logged once per tag until the tag is back
// under budget. 0 removes the budget.
void setBudget(MemoryTag tag, std::uint64_t bytes);

// Logs one line per tag with live blocks and returns the total live blocks.
std::uint64_t reportLeaks();

} // namespace memory

// Standard-library allocator charging a tag: std::vector<T, TagAllocator<T, MemoryTag::Ecs>>.
template <typename T, MemoryTag Tag = MemoryTag::General>
class TagAllocator
{
public:
    using value_type = T;
    template <typename U>
    struct rebind {
        using other = TagAllocator<U, Tag>;
    };

    TagAllocator() noexcept = default;
    template <typename U>
    TagAllocator(const TagAllocator<U, Tag>&) noexcept
    {
    }

    T* allocate(std::size_t count)
    {
        if (count > static_cast<std::size_t>(-1) / sizeof(T)) {
            throw std::bad_array_new_length();
        }
        return static_cast<T*>(memory::allocate(Tag, count * sizeof(T), alignof(T)));
    }
    void deallocate(T* pointer, std::size_t count) noexcept
    {
        memory::deallocate(Tag, pointer, count * sizeof(T), alignof(T));
    }

    template <typename U>
    bool operator==(const TagAllocator<U, Tag>&) const noexcept
    {
        return true;
    }
};

// Bump allocator over one block charged to a tag. Not thread-safe: one per
// thread or per frame owner. Objects are not destroyed by reset(): use it for
// trivially destructible data.
class LinearAllocator
{
public:
    explicit LinearAllocator(std::size_t capacityBytes, MemoryTag tag = MemoryTag::Frame);
    ~LinearAllocator();
    LinearAllocator(const LinearAllocator&) = delete;
    LinearAllocator& operator=(const LinearAllocator&) = delete;
    LinearAllocator(LinearAllocator&&) = delete;
    LinearAllocator& operator=(LinearAllocator&&) = delete;

    // nullptr when the block is exhausted (the caller decides what to do).
    void* allocate(std::size_t size, std::size_t alignment = alignof(std::max_align_t)) noexcept;

    template <typename T>
    T* allocateArray(std::size_t count) noexcept
    {
        if (count > static_cast<std::size_t>(-1) / sizeof(T)) {
            return nullptr;
        }
        return static_cast<T*>(allocate(count * sizeof(T), alignof(T)));
    }

    // Frees everything at once.
    void reset() noexcept
    {
        m_used = 0;
    }

    std::size_t used() const noexcept
    {
        return m_used;
    }
    std::size_t capacity() const noexcept
    {
        return m_capacity;
    }
    // The most ever in use between resets: what to size the block to.
    std::size_t highWaterMark() const noexcept
    {
        return m_highWater;
    }

private:
    std::byte* m_block = nullptr;
    std::size_t m_capacity = 0;
    std::size_t m_used = 0;
    std::size_t m_highWater = 0;
    MemoryTag m_tag;
};

// Fixed-size object pool. Chunks of `chunkObjects` are allocated on demand and
// never move, so pointers stay valid until destroy(). Not thread-safe.
// Destroying the pool releases its storage, but live objects' destructors do
// not run. Call destroy() for every object before destroying the pool.
template <typename T>
class PoolAllocator
{
public:
    explicit PoolAllocator(std::size_t chunkObjects = 256, MemoryTag tag = MemoryTag::General)
        : m_chunkObjects(chunkObjects > 0 ? chunkObjects : 1), m_tag(tag)
    {
    }
    ~PoolAllocator()
    {
        for (Slot* chunk : m_chunks) {
            memory::deallocate(m_tag, chunk, m_chunkObjects * sizeof(Slot), alignof(Slot));
        }
    }
    PoolAllocator(const PoolAllocator&) = delete;
    PoolAllocator& operator=(const PoolAllocator&) = delete;
    PoolAllocator(PoolAllocator&&) = delete;
    PoolAllocator& operator=(PoolAllocator&&) = delete;

    template <typename... Args>
    T* create(Args&&... args)
    {
        if (m_free == nullptr) {
            grow();
        }
        Slot* slot = m_free;
        Slot* next = slot->next;
        T* object = nullptr;
        try {
            // Placement construction uses the pool's existing owned storage.
            // NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
            object = new (static_cast<void*>(slot)) T(std::forward<Args>(args)...);
        } catch (...) {
            // A constructor can overwrite the union's link before it throws.
            slot->next = next;
            throw;
        }
        m_free = next;
        ++m_live;
        return object;
    }

    void destroy(T* object) noexcept
    {
        if (object == nullptr) {
            return;
        }
        object->~T();
        Slot* slot = reinterpret_cast<Slot*>(object); // NOLINT: storage came from a Slot
        slot->next = m_free;
        m_free = slot;
        --m_live;
    }

    std::size_t liveCount() const noexcept
    {
        return m_live;
    }
    std::size_t capacity() const noexcept
    {
        return m_chunks.size() * m_chunkObjects;
    }

private:
    union Slot {
        Slot* next;
        alignas(T) std::byte storage[sizeof(T)];
    };

    void grow()
    {
        if (m_chunkObjects > static_cast<std::size_t>(-1) / sizeof(Slot)) {
            throw std::bad_array_new_length();
        }
        auto* chunk = static_cast<Slot*>(
            memory::allocate(m_tag, m_chunkObjects * sizeof(Slot), alignof(Slot)));
        try {
            m_chunks.push_back(chunk);
        } catch (...) {
            memory::deallocate(m_tag, chunk, m_chunkObjects * sizeof(Slot), alignof(Slot));
            throw;
        }
        for (std::size_t i = m_chunkObjects; i-- > 0;) {
            chunk[i].next = m_free;
            m_free = &chunk[i];
        }
    }

    std::vector<Slot*> m_chunks;
    Slot* m_free = nullptr;
    std::size_t m_chunkObjects;
    std::size_t m_live = 0;
    MemoryTag m_tag;
};

} // namespace ge
