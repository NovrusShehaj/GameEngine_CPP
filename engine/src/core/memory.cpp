// engine/src/core/memory.cpp
#include "core/memory.h"

#include "core/log.h"

#include <array>
#include <cstdlib>

namespace ge
{

namespace
{

struct TagState {
    std::atomic<std::uint64_t> liveBytes{0};
    std::atomic<std::uint64_t> peakBytes{0};
    std::atomic<std::uint64_t> liveBlocks{0};
    std::atomic<std::uint64_t> totalAllocations{0};
    std::atomic<std::uint64_t> budgetBytes{0};
    std::atomic<std::uint64_t> budgetViolations{0};
    std::atomic<bool> overBudgetLogged{false};
};

constexpr std::size_t kTagCount = static_cast<std::size_t>(MemoryTag::Count);

std::array<TagState, kTagCount>& states()
{
    static std::array<TagState, kTagCount> s_states;
    return s_states;
}

TagState& state(MemoryTag tag)
{
    const auto index = static_cast<std::size_t>(tag);
    return states()[index < kTagCount ? index : 0];
}

bool powerOfTwo(std::size_t value)
{
    return value != 0 && (value & (value - 1)) == 0;
}

} // namespace

const char* memoryTagName(MemoryTag tag)
{
    static constexpr std::array<const char*, kTagCount> kNames = {
        "general", "ecs", "render", "assets",    "physics",
        "audio",   "net", "world",  "scripting", "frame"};
    const auto index = static_cast<std::size_t>(tag);
    return index < kTagCount ? kNames[index] : "unknown";
}

namespace memory
{

void* allocate(MemoryTag tag, std::size_t size, std::size_t alignment)
{
    if (!powerOfTwo(alignment)) {
        throw std::bad_alloc();
    }
    const std::size_t bytes = size != 0 ? size : 1;
    void* pointer = ::operator new(bytes, std::align_val_t(alignment));

    TagState& s = state(tag);
    const std::uint64_t live = s.liveBytes.fetch_add(size, std::memory_order_relaxed) + size;
    s.liveBlocks.fetch_add(1, std::memory_order_relaxed);
    s.totalAllocations.fetch_add(1, std::memory_order_relaxed);
    std::uint64_t peak = s.peakBytes.load(std::memory_order_relaxed);
    while (live > peak &&
           !s.peakBytes.compare_exchange_weak(peak, live, std::memory_order_relaxed)) {
    }
    const std::uint64_t budget = s.budgetBytes.load(std::memory_order_relaxed);
    if (budget != 0 && live > budget) {
        s.budgetViolations.fetch_add(1, std::memory_order_relaxed);
        if (!s.overBudgetLogged.exchange(true, std::memory_order_relaxed)) {
            GE_LOG_ERROR("memory: tag '" << memoryTagName(tag) << "' is over budget: " << live
                                         << " of " << budget << " bytes");
        }
    }
    return pointer;
}

void deallocate(MemoryTag tag, void* pointer, std::size_t size, std::size_t alignment) noexcept
{
    if (pointer == nullptr) {
        return;
    }
    ::operator delete(pointer, std::align_val_t(alignment));
    TagState& s = state(tag);
    const std::uint64_t live = s.liveBytes.fetch_sub(size, std::memory_order_relaxed) - size;
    s.liveBlocks.fetch_sub(1, std::memory_order_relaxed);
    const std::uint64_t budget = s.budgetBytes.load(std::memory_order_relaxed);
    if (budget == 0 || live <= budget) {
        s.overBudgetLogged.store(false, std::memory_order_relaxed);
    }
}

MemoryStats stats(MemoryTag tag)
{
    const TagState& s = state(tag);
    MemoryStats out;
    out.liveBytes = s.liveBytes.load(std::memory_order_relaxed);
    out.peakBytes = s.peakBytes.load(std::memory_order_relaxed);
    out.liveBlocks = s.liveBlocks.load(std::memory_order_relaxed);
    out.totalAllocations = s.totalAllocations.load(std::memory_order_relaxed);
    out.budgetBytes = s.budgetBytes.load(std::memory_order_relaxed);
    out.budgetViolations = s.budgetViolations.load(std::memory_order_relaxed);
    return out;
}

void setBudget(MemoryTag tag, std::uint64_t bytes)
{
    TagState& s = state(tag);
    s.budgetBytes.store(bytes, std::memory_order_relaxed);
    s.overBudgetLogged.store(false, std::memory_order_relaxed);
}

std::uint64_t reportLeaks()
{
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < kTagCount; ++i) {
        const MemoryStats s = stats(static_cast<MemoryTag>(i));
        if (s.liveBlocks != 0) {
            total += s.liveBlocks;
            GE_LOG_ERROR("memory leak: tag '" << memoryTagName(static_cast<MemoryTag>(i))
                                              << "' has " << s.liveBlocks << " live block(s), "
                                              << s.liveBytes << " bytes");
        }
    }
    if (total == 0) {
        GE_LOG_INFO("memory: no tracked allocations are live");
    }
    return total;
}

} // namespace memory

LinearAllocator::LinearAllocator(std::size_t capacityBytes, MemoryTag tag)
    : m_block(
          static_cast<std::byte*>(memory::allocate(tag, capacityBytes, alignof(std::max_align_t)))),
      m_capacity(capacityBytes), m_tag(tag)
{
}

LinearAllocator::~LinearAllocator()
{
    memory::deallocate(m_tag, m_block, m_capacity, alignof(std::max_align_t));
}

void* LinearAllocator::allocate(std::size_t size, std::size_t alignment) noexcept
{
    if (!powerOfTwo(alignment)) {
        return nullptr;
    }
    const auto base = reinterpret_cast<std::uintptr_t>(m_block); // NOLINT: alignment arithmetic
    const std::uintptr_t current = base + m_used;
    const std::uintptr_t aligned =
        (current + (alignment - 1)) & ~(static_cast<std::uintptr_t>(alignment) - 1);
    const std::size_t offset = static_cast<std::size_t>(aligned - base);
    if (offset > m_capacity || size > m_capacity - offset) {
        return nullptr;
    }
    m_used = offset + size;
    if (m_used > m_highWater) {
        m_highWater = m_used;
    }
    return m_block + offset;
}

} // namespace ge
