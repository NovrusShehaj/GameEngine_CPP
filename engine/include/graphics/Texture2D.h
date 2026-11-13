// engine/include/graphics/Texture2D.h
// Texture2D (PR-07): move-only GL texture wrapper with bounded upload sizes
// (PR-20: loader hardening). Retains the CPU-side pixels so a texture can be
// re-uploaded after context loss in a later milestone; the memory bound keeps
// a malformed file from allocating unbounded data.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ge
{

class Texture2D
{
public:
    // RGBA8, 4 bytes per pixel.
    static constexpr std::size_t kBytesPerPixel = 4;
    // Hard upload bound (PR-20): 4096x4096 RGBA8 = 64 MiB.
    static constexpr std::size_t kMaxDimension = 4096;

    Texture2D() = default;
    // `pixels` must contain width*height*4 bytes. Throws std::runtime_error on
    // zero/negative dimensions, oversize dimensions, short pixel buffers, or
    // GL upload failure.
    Texture2D(std::uint32_t width, std::uint32_t height, const std::uint8_t* pixels);
    ~Texture2D();

    Texture2D(const Texture2D&) = delete;
    Texture2D& operator=(const Texture2D&) = delete;
    Texture2D(Texture2D&& other) noexcept;
    Texture2D& operator=(Texture2D&& other) noexcept;

    bool valid() const
    {
        return m_handle != 0;
    }
    std::uint32_t handle() const
    {
        return m_handle;
    }
    std::uint32_t width() const
    {
        return m_width;
    }
    std::uint32_t height() const
    {
        return m_height;
    }

    void bind(std::uint32_t unit = 0) const;
    static void unbind();

private:
    void destroy() noexcept;

    std::uint32_t m_handle = 0;
    std::uint32_t m_width = 0;
    std::uint32_t m_height = 0;
};

} // namespace ge
