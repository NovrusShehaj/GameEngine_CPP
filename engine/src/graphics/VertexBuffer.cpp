// engine/src/graphics/VertexBuffer.cpp (PR-06/07)
#include "graphics/VertexBuffer.h"
#include "graphics/gl_enums.h"
#include "graphics/gl_loader.h"

#include <stdexcept>

namespace ge
{

VertexBuffer::VertexBuffer(const void* data, std::size_t sizeBytes) : m_sizeBytes(sizeBytes)
{
    gl::GenBuffers(1, &m_handle);
    if (m_handle == 0) {
        throw std::runtime_error("VertexBuffer: glGenBuffers produced no handle");
    }
    gl::BindBuffer(gl::GL_ARRAY_BUFFER, m_handle);
    gl::BufferData(gl::GL_ARRAY_BUFFER, sizeBytes, data, gl::GL_STATIC_DRAW);
    gl::BindBuffer(gl::GL_ARRAY_BUFFER, 0);
}

VertexBuffer::~VertexBuffer()
{
    destroy();
}

VertexBuffer::VertexBuffer(VertexBuffer&& other) noexcept
    : m_handle(other.m_handle), m_sizeBytes(other.m_sizeBytes)
{
    other.m_handle = 0;
    other.m_sizeBytes = 0;
}

VertexBuffer& VertexBuffer::operator=(VertexBuffer&& other) noexcept
{
    if (this != &other) {
        destroy();
        m_handle = other.m_handle;
        m_sizeBytes = other.m_sizeBytes;
        other.m_handle = 0;
        other.m_sizeBytes = 0;
    }
    return *this;
}

void VertexBuffer::bind() const
{
    if (m_handle != 0) {
        gl::BindBuffer(gl::GL_ARRAY_BUFFER, m_handle);
    }
}

void VertexBuffer::unbind()
{
    gl::BindBuffer(gl::GL_ARRAY_BUFFER, 0);
}

void VertexBuffer::destroy() noexcept
{
    if (m_handle != 0) {
        gl::DeleteBuffers(1, &m_handle);
        m_handle = 0;
        m_sizeBytes = 0;
    }
}

} // namespace ge
