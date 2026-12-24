// engine/include/graphics/VertexArray.h
// VertexArray (PR-06/07): move-only VAO binding a vertex/index buffer pair
// with an explicit layout. The M1 layout model is contiguous float attributes
// (addFloatAttribute-style) laid out tightly in buffer order.
//
// Sizing contract: `floatCount` is the number of floats in `vertexData`; the
// stride is derived from `layout` (sum of attribute counts) and the vertex
// count is floatCount / strideComponents. This makes out-of-bounds reads
// impossible and mismatches a construction-time error.
#pragma once

#include "graphics/IndexBuffer.h"
#include "graphics/VertexBuffer.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace ge
{

class VertexArray
{
public:
    struct FloatAttribute {
        int count;       // 1..4 components
        bool normalized; // for float data usually false
    };

    // Throws std::runtime_error on an empty/invalid layout, a floatCount that
    // does not divide evenly, or a GL allocation failure.
    VertexArray(const float* vertexData, std::size_t floatCount,
                const std::vector<FloatAttribute>& layout, const std::uint32_t* indexData,
                std::size_t indexCount);
    ~VertexArray();

    VertexArray(const VertexArray&) = delete;
    VertexArray& operator=(const VertexArray&) = delete;
    VertexArray(VertexArray&& other) noexcept;
    VertexArray& operator=(VertexArray&& other) noexcept;

    void bind() const;
    static void unbind();

    std::size_t indexCount() const
    {
        return m_indexBuffer.count();
    }
    std::size_t vertexCount() const
    {
        return m_vertexCount;
    }
    bool valid() const
    {
        return m_handle != 0;
    }

private:
    void destroy() noexcept;

    std::uint32_t m_handle = 0;
    std::size_t m_vertexCount = 0;
    VertexBuffer m_vertexBuffer;
    IndexBuffer m_indexBuffer;
};

} // namespace ge
