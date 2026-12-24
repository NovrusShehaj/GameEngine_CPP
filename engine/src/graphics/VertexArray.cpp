// engine/src/graphics/VertexArray.cpp (PR-06/07)
#include "graphics/VertexArray.h"
#include "graphics/gl_enums.h"
#include "graphics/gl_loader.h"

#include <stdexcept>

namespace ge
{

namespace
{
std::size_t strideComponentsOf(const std::vector<VertexArray::FloatAttribute>& layout)
{
    if (layout.empty()) {
        throw std::runtime_error("VertexArray: layout must not be empty");
    }
    std::size_t components = 0;
    for (const auto& attr : layout) {
        if (attr.count < 1 || attr.count > 4) {
            throw std::runtime_error("VertexArray: attribute count must be 1..4");
        }
        components += static_cast<std::size_t>(attr.count);
    }
    return components;
}
} // namespace

VertexArray::VertexArray(const float* vertexData, std::size_t floatCount,
                         const std::vector<FloatAttribute>& layout, const std::uint32_t* indexData,
                         std::size_t indexCount)
    : m_vertexBuffer(vertexData, floatCount * sizeof(float)), m_indexBuffer(indexData, indexCount)
{
    const std::size_t strideComponents = strideComponentsOf(layout);
    if (strideComponents == 0 || floatCount % strideComponents != 0) {
        throw std::runtime_error("VertexArray: floatCount does not match the attribute layout");
    }
    m_vertexCount = floatCount / strideComponents;

    gl::GenVertexArrays(1, &m_handle);
    if (m_handle == 0) {
        throw std::runtime_error("VertexArray: glGenVertexArrays produced no handle");
    }
    gl::BindVertexArray(m_handle);
    m_vertexBuffer.bind();
    m_indexBuffer.bind();

    const int strideBytes = static_cast<int>(strideComponents * sizeof(float));
    std::size_t offset = 0;
    std::uint32_t attribIndex = 0;
    for (const auto& attr : layout) {
        // GL takes the attribute's byte offset into the bound buffer as a pointer.
        const void* pointer =
            reinterpret_cast<const void*>(offset); // NOLINT(performance-no-int-to-ptr)
        gl::VertexAttribPointer(attribIndex, attr.count, gl::GL_FLOAT, attr.normalized, strideBytes,
                                pointer);
        gl::EnableVertexAttribArray(attribIndex);
        offset += static_cast<std::size_t>(attr.count) * sizeof(float);
        ++attribIndex;
    }

    gl::BindVertexArray(0);
    VertexBuffer::unbind();
    IndexBuffer::unbind();
}

VertexArray::~VertexArray()
{
    destroy();
}

VertexArray::VertexArray(VertexArray&& other) noexcept
    : m_handle(other.m_handle), m_vertexCount(other.m_vertexCount),
      m_vertexBuffer(std::move(other.m_vertexBuffer)), m_indexBuffer(std::move(other.m_indexBuffer))
{
    other.m_handle = 0;
    other.m_vertexCount = 0;
}

VertexArray& VertexArray::operator=(VertexArray&& other) noexcept
{
    if (this != &other) {
        destroy();
        m_handle = other.m_handle;
        m_vertexCount = other.m_vertexCount;
        m_vertexBuffer = std::move(other.m_vertexBuffer);
        m_indexBuffer = std::move(other.m_indexBuffer);
        other.m_handle = 0;
        other.m_vertexCount = 0;
    }
    return *this;
}

void VertexArray::bind() const
{
    if (m_handle != 0) {
        gl::BindVertexArray(m_handle);
    }
}

void VertexArray::unbind()
{
    gl::BindVertexArray(0);
}

void VertexArray::destroy() noexcept
{
    if (m_handle != 0) {
        gl::DeleteVertexArrays(1, &m_handle);
        m_handle = 0;
        m_vertexCount = 0;
    }
}

} // namespace ge
