// engine/src/graphics/Texture2D.cpp (PR-07/20)
#include "graphics/Texture2D.h"
#include "graphics/gl_enums.h"
#include "graphics/gl_loader.h"

#include <stdexcept>

namespace ge {

Texture2D::Texture2D(std::uint32_t width, std::uint32_t height,
                     const std::uint8_t* pixels) {
    if (width == 0 || height == 0) {
        throw std::runtime_error("Texture2D: zero dimension");
    }
    if (width > kMaxDimension || height > kMaxDimension) {
        throw std::runtime_error("Texture2D: dimensions exceed kMaxDimension (4096)");
    }
    if (pixels == nullptr) {
        throw std::runtime_error("Texture2D: null pixel data");
    }

    m_width = width;
    m_height = height;

    gl::GenTextures(1, &m_handle);
    if (m_handle == 0) {
        throw std::runtime_error("Texture2D: glGenTextures produced no handle");
    }
    gl::BindTexture(gl::GL_TEXTURE_2D, m_handle);
    gl::TexImage2D(gl::GL_TEXTURE_2D, 0, static_cast<int>(gl::GL_RGBA8),
                   static_cast<int>(width), static_cast<int>(height), 0,
                   gl::GL_RGBA, gl::GL_UNSIGNED_BYTE, pixels);
    gl::TexParameteri(gl::GL_TEXTURE_2D, gl::GL_TEXTURE_MIN_FILTER, gl::GL_LINEAR);
    gl::TexParameteri(gl::GL_TEXTURE_2D, gl::GL_TEXTURE_MAG_FILTER, gl::GL_LINEAR);
    gl::TexParameteri(gl::GL_TEXTURE_2D, gl::GL_TEXTURE_WRAP_S, gl::GL_CLAMP_TO_EDGE);
    gl::TexParameteri(gl::GL_TEXTURE_2D, gl::GL_TEXTURE_WRAP_T, gl::GL_CLAMP_TO_EDGE);
    gl::BindTexture(gl::GL_TEXTURE_2D, 0);
}

Texture2D::~Texture2D() { destroy(); }

Texture2D::Texture2D(Texture2D&& other) noexcept
    : m_handle(other.m_handle), m_width(other.m_width), m_height(other.m_height) {
    other.m_handle = 0;
    other.m_width = 0;
    other.m_height = 0;
}

Texture2D& Texture2D::operator=(Texture2D&& other) noexcept {
    if (this != &other) {
        destroy();
        m_handle = other.m_handle;
        m_width = other.m_width;
        m_height = other.m_height;
        other.m_handle = 0;
        other.m_width = 0;
        other.m_height = 0;
    }
    return *this;
}

void Texture2D::bind(std::uint32_t unit) const {
    if (m_handle != 0) {
        gl::ActiveTexture(gl::GL_TEXTURE0 + unit);
        gl::BindTexture(gl::GL_TEXTURE_2D, m_handle);
    }
}

void Texture2D::unbind() {
    gl::BindTexture(gl::GL_TEXTURE_2D, 0);
}

void Texture2D::destroy() noexcept {
    if (m_handle != 0) {
        gl::DeleteTextures(1, &m_handle);
        m_handle = 0;
        m_width = 0;
        m_height = 0;
    }
}

} // namespace ge
