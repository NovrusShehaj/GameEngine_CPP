// engine/include/graphics/gl_enums.h
// The subset of OpenGL enum values the M1 engine uses. These numeric values
// are fixed by the OpenGL specification; mirroring them keeps the engine's
// supported headers self-contained (no external GL header required) and makes
// the used surface auditable. PR-07.
#pragma once

#include <cstdint>

namespace ge::gl
{

inline constexpr std::uint32_t GL_FALSE = 0;
inline constexpr std::uint32_t GL_TRUE = 1;

// Buffer bits for Clear.
inline constexpr std::uint32_t GL_DEPTH_BUFFER_BIT = 0x00000100;
inline constexpr std::uint32_t GL_COLOR_BUFFER_BIT = 0x00004000;

// Capabilities.
inline constexpr std::uint32_t GL_DEPTH_TEST = 0x0B71;
inline constexpr std::uint32_t GL_BLEND = 0x0BE2;

// Blend factors.
inline constexpr std::uint32_t GL_SRC_ALPHA = 0x0302;
inline constexpr std::uint32_t GL_ONE_MINUS_SRC_ALPHA = 0x0303;

// Primitives and types.
inline constexpr std::uint32_t GL_TRIANGLES = 0x0004;
inline constexpr std::uint32_t GL_FLOAT = 0x1406;
inline constexpr std::uint32_t GL_UNSIGNED_INT = 0x1405;
inline constexpr std::uint32_t GL_UNSIGNED_BYTE = 0x1401;

// Buffer objects.
inline constexpr std::uint32_t GL_ARRAY_BUFFER = 0x8892;
inline constexpr std::uint32_t GL_ELEMENT_ARRAY_BUFFER = 0x8893;
inline constexpr std::uint32_t GL_STATIC_DRAW = 0x88E4;

// Shaders.
inline constexpr std::uint32_t GL_VERTEX_SHADER = 0x8B31;
inline constexpr std::uint32_t GL_FRAGMENT_SHADER = 0x8B30;
inline constexpr std::uint32_t GL_COMPILE_STATUS = 0x8B81;
inline constexpr std::uint32_t GL_LINK_STATUS = 0x8B82;

// Textures.
inline constexpr std::uint32_t GL_TEXTURE_2D = 0x0DE1;
inline constexpr std::uint32_t GL_RGB = 0x1907;
inline constexpr std::uint32_t GL_RGBA = 0x1908;
inline constexpr std::uint32_t GL_RGBA8 = 0x8058;
inline constexpr std::uint32_t GL_NEAREST = 0x2600;
inline constexpr std::uint32_t GL_LINEAR = 0x2601;
inline constexpr std::uint32_t GL_TEXTURE_MAG_FILTER = 0x2800;
inline constexpr std::uint32_t GL_TEXTURE_MIN_FILTER = 0x2801;
inline constexpr std::uint32_t GL_TEXTURE_WRAP_S = 0x2802;
inline constexpr std::uint32_t GL_TEXTURE_WRAP_T = 0x2803;
inline constexpr std::uint32_t GL_CLAMP_TO_EDGE = 0x812F;
inline constexpr std::uint32_t GL_TEXTURE0 = 0x84C0;

// Capability and version queries (M1-09/M1-14).
inline constexpr std::uint32_t GL_VERSION = 0x1F02;
inline constexpr std::uint32_t GL_RENDERER = 0x1F01;
inline constexpr std::uint32_t GL_VENDOR = 0x1F00;
inline constexpr std::uint32_t GL_NO_ERROR = 0;
inline constexpr std::uint32_t GL_PACK_ALIGNMENT = 0x0D05;

// Framebuffer objects and renderbuffers (M1-14).
inline constexpr std::uint32_t GL_FRAMEBUFFER = 0x8D40;
inline constexpr std::uint32_t GL_RENDERBUFFER = 0x8D41;
inline constexpr std::uint32_t GL_COLOR_ATTACHMENT0 = 0x8CE0;
inline constexpr std::uint32_t GL_DEPTH_ATTACHMENT = 0x8D00;
inline constexpr std::uint32_t GL_DEPTH_COMPONENT24 = 0x81A6;
inline constexpr std::uint32_t GL_FRAMEBUFFER_COMPLETE = 0x8CD5;

} // namespace ge::gl
