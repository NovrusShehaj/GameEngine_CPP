// engine/include/graphics/VertexBuffer.h
// VertexBuffer (PR-06/07): move-only GPU buffer wrapper. Zero on destroy,
// noexcept destruction, no copy (PR-06 ownership rules).
#pragma once

#include <cstddef>
#include <cstdint>

namespace ge
{

class VertexBuffer
{
public:
    // Uploads `sizeBytes` from `data` (may be null to reserve). Throws
    // std::runtime_error on GL allocation failure.
    VertexBuffer(const void* data, std::size_t sizeBytes);
    ~VertexBuffer();

    VertexBuffer(const VertexBuffer&) = delete;
    VertexBuffer& operator=(const VertexBuffer&) = delete;
    VertexBuffer(VertexBuffer&& other) noexcept;
    VertexBuffer& operator=(VertexBuffer&& other) noexcept;

    void bind() const;
    static void unbind();

    std::uint32_t handle() const
    {
        return m_handle;
    }
    std::size_t sizeBytes() const
    {
        return m_sizeBytes;
    }
    // A moved-from buffer (or failed construction) has handle 0.
    bool valid() const
    {
        return m_handle != 0;
    }

private:
    void destroy() noexcept;

    std::uint32_t m_handle = 0;
    std::size_t m_sizeBytes = 0;
};

} // namespace ge
