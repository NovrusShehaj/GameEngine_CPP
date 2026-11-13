// engine/include/graphics/IndexBuffer.h
// IndexBuffer (PR-06/07): move-only element buffer. Count is checked against
// the GL_UNSIGNED_INT index type used by all M1 draw calls.
#pragma once

#include <cstddef>
#include <cstdint>

namespace ge
{

class IndexBuffer
{
public:
    // Uploads `count` 32-bit indices from `data`.
    IndexBuffer(const std::uint32_t* data, std::size_t count);
    ~IndexBuffer();

    IndexBuffer(const IndexBuffer&) = delete;
    IndexBuffer& operator=(const IndexBuffer&) = delete;
    IndexBuffer(IndexBuffer&& other) noexcept;
    IndexBuffer& operator=(IndexBuffer&& other) noexcept;

    void bind() const;
    static void unbind();

    std::uint32_t handle() const
    {
        return m_handle;
    }
    std::size_t count() const
    {
        return m_count;
    }
    bool valid() const
    {
        return m_handle != 0;
    }

private:
    void destroy() noexcept;

    std::uint32_t m_handle = 0;
    std::size_t m_count = 0;
};

} // namespace ge
