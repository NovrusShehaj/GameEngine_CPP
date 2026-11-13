// engine/src/graphics/IndexBuffer.cpp (PR-06/07)
#include "graphics/IndexBuffer.h"
#include "graphics/gl_enums.h"
#include "graphics/gl_loader.h"

#include <stdexcept>

namespace ge
{

IndexBuffer::IndexBuffer(const std::uint32_t* data, std::size_t count) : m_count(count)
{
    gl::GenBuffers(1, &m_handle);
    if (m_handle == 0) {
        throw std::runtime_error("IndexBuffer: glGenBuffers produced no handle");
    }
    gl::BindBuffer(gl::GL_ELEMENT_ARRAY_BUFFER, m_handle);
    gl::BufferData(gl::GL_ELEMENT_ARRAY_BUFFER, count * sizeof(std::uint32_t), data,
                   gl::GL_STATIC_DRAW);
    gl::BindBuffer(gl::GL_ELEMENT_ARRAY_BUFFER, 0);
}

IndexBuffer::~IndexBuffer()
{
    destroy();
}

IndexBuffer::IndexBuffer(IndexBuffer&& other) noexcept
    : m_handle(other.m_handle), m_count(other.m_count)
{
    other.m_handle = 0;
    other.m_count = 0;
}

IndexBuffer& IndexBuffer::operator=(IndexBuffer&& other) noexcept
{
    if (this != &other) {
        destroy();
        m_handle = other.m_handle;
        m_count = other.m_count;
        other.m_handle = 0;
        other.m_count = 0;
    }
    return *this;
}

void IndexBuffer::bind() const
{
    if (m_handle != 0) {
        gl::BindBuffer(gl::GL_ELEMENT_ARRAY_BUFFER, m_handle);
    }
}

void IndexBuffer::unbind()
{
    gl::BindBuffer(gl::GL_ELEMENT_ARRAY_BUFFER, 0);
}

void IndexBuffer::destroy() noexcept
{
    if (m_handle != 0) {
        gl::DeleteBuffers(1, &m_handle);
        m_handle = 0;
        m_count = 0;
    }
}

} // namespace ge
