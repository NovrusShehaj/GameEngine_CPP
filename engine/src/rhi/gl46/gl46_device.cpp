// engine/src/rhi/gl46/gl46_device.cpp
// OpenGL 4.6 Core RHI backend (M3-01, D-02, D-03, D-04).
//
// Invariant: this translation unit (alongside generated glad.c) is the ONLY
// place in the entire engine that includes OpenGL headers or calls gl* symbols.
//
// Features:
//  - Generated glad loader for OpenGL 4.6 Core + KHR_debug + BPTC/RGTC/S3TC/Aniso
//  - Direct State Access (DSA) and immutable storage (glNamedBufferStorage,
//    glTextureStorage2D/3D/2DMultisample, glCreateVertexArrays, glCreateFramebuffers)
//  - Persistent-mapped coherent CPU->GPU ring buffers
//  - Program Interface Query reflection (uniforms, UBOs, SSBOs) at link time
//  - GL_KHR_debug object labels, synchronous error callback, RenderDoc groups
//  - Redundant-call eliminating GL State Cache with telemetry
#include "rhi/rhi_device.h"

#include "core/log.h"
#include "glad/glad.h"

#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace ge::rhi
{

namespace
{

std::atomic<std::uint64_t> g_glDebugErrorCount{0};

void labelObject(GLenum identifier, GLuint name, const std::string& label, bool supported)
{
    if (!supported || name == 0 || label.empty() || glObjectLabel == nullptr) {
        return;
    }
    glObjectLabel(identifier, name, static_cast<GLsizei>(label.size()), label.c_str());
}

void APIENTRY glDebugCallback(GLenum /*source*/, GLenum type, GLuint id, GLenum severity,
                              GLsizei /*length*/, const GLchar* message, const void* /*userParam*/)
{
    // Ignore driver-internal buffer placement info notes (e.g. NVIDIA 131185).
    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION || id == 131185u || id == 131218u) {
        return;
    }
    const char* msg = message != nullptr ? message : "(null)";
    if (type == GL_DEBUG_TYPE_ERROR || severity == GL_DEBUG_SEVERITY_HIGH) {
        g_glDebugErrorCount.fetch_add(1, std::memory_order_relaxed);
        GE_LOG_ERROR("GL46 KHR_debug [" << id << "]: " << msg);
    } else if (severity == GL_DEBUG_SEVERITY_MEDIUM) {
        GE_LOG_WARN("GL46 KHR_debug [" << id << "]: " << msg);
    }
}

struct GlFormatMapping {
    GLenum internalFormat = GL_RGBA8;
    GLenum baseFormat = GL_RGBA;
    GLenum pixelType = GL_UNSIGNED_BYTE;
    bool compressed = false;
};

GlFormatMapping mapTextureFormat(TextureFormat format)
{
    switch (format) {
    case TextureFormat::RGBA8_UNORM:
        return {GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, false};
    case TextureFormat::SRGB8_ALPHA8:
        return {GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, false};
    case TextureFormat::RG8_UNORM:
        return {GL_RG8, GL_RG, GL_UNSIGNED_BYTE, false};
    case TextureFormat::R8_UNORM:
        return {GL_R8, GL_RED, GL_UNSIGNED_BYTE, false};
    case TextureFormat::R16F:
        return {GL_R16F, GL_RED, GL_FLOAT, false};
    case TextureFormat::RG16F:
        return {GL_RG16F, GL_RG, GL_FLOAT, false};
    case TextureFormat::RGBA16F:
        return {GL_RGBA16F, GL_RGBA, GL_FLOAT, false};
    case TextureFormat::R11G11B10F:
        return {GL_R11F_G11F_B10F, GL_RGB, GL_FLOAT, false};
    case TextureFormat::R32F:
        return {GL_R32F, GL_RED, GL_FLOAT, false};
    case TextureFormat::RG32F:
        return {GL_RG32F, GL_RG, GL_FLOAT, false};
    case TextureFormat::RGBA32F:
        return {GL_RGBA32F, GL_RGBA, GL_FLOAT, false};
    case TextureFormat::R32UI:
        return {GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, false};
    case TextureFormat::DEPTH24_STENCIL8:
        return {GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, false};
    case TextureFormat::DEPTH32F:
        return {GL_DEPTH_COMPONENT32F, GL_DEPTH_COMPONENT, GL_FLOAT, false};
    case TextureFormat::BC7_UNORM:
        return {GL_COMPRESSED_RGBA_BPTC_UNORM, GL_RGBA, GL_UNSIGNED_BYTE, true};
    case TextureFormat::BC7_SRGB:
        return {GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM, GL_RGBA, GL_UNSIGNED_BYTE, true};
    case TextureFormat::BC5_UNORM:
        return {GL_COMPRESSED_RG_RGTC2, GL_RG, GL_UNSIGNED_BYTE, true};
    }
    return {GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, false};
}

GLenum mapCompareOp(CompareOp op) noexcept
{
    switch (op) {
    case CompareOp::Never:
        return GL_NEVER;
    case CompareOp::Less:
        return GL_LESS;
    case CompareOp::Equal:
        return GL_EQUAL;
    case CompareOp::LessEqual:
        return GL_LEQUAL;
    case CompareOp::Greater:
        return GL_GREATER;
    case CompareOp::NotEqual:
        return GL_NOTEQUAL;
    case CompareOp::GreaterEqual:
        return GL_GEQUAL;
    case CompareOp::Always:
        return GL_ALWAYS;
    }
    return GL_LESS;
}

GLenum mapWrapMode(WrapMode mode) noexcept
{
    switch (mode) {
    case WrapMode::Repeat:
        return GL_REPEAT;
    case WrapMode::ClampToEdge:
        return GL_CLAMP_TO_EDGE;
    case WrapMode::ClampToBorder:
        return GL_CLAMP_TO_BORDER;
    case WrapMode::MirroredRepeat:
        return GL_MIRRORED_REPEAT;
    }
    return GL_REPEAT;
}

GLenum mapBlendFactor(BlendFactor f) noexcept
{
    switch (f) {
    case BlendFactor::Zero:
        return GL_ZERO;
    case BlendFactor::One:
        return GL_ONE;
    case BlendFactor::SrcAlpha:
        return GL_SRC_ALPHA;
    case BlendFactor::OneMinusSrcAlpha:
        return GL_ONE_MINUS_SRC_ALPHA;
    case BlendFactor::DstAlpha:
        return GL_DST_ALPHA;
    case BlendFactor::OneMinusDstAlpha:
        return GL_ONE_MINUS_DST_ALPHA;
    }
    return GL_ONE;
}

GLenum mapBlendOp(BlendOp op) noexcept
{
    switch (op) {
    case BlendOp::Add:
        return GL_FUNC_ADD;
    case BlendOp::Subtract:
        return GL_FUNC_SUBTRACT;
    case BlendOp::ReverseSubtract:
        return GL_FUNC_REVERSE_SUBTRACT;
    case BlendOp::Min:
        return GL_MIN;
    case BlendOp::Max:
        return GL_MAX;
    }
    return GL_FUNC_ADD;
}

GLenum mapTopology(PrimitiveTopology topo) noexcept
{
    switch (topo) {
    case PrimitiveTopology::Triangles:
        return GL_TRIANGLES;
    case PrimitiveTopology::Lines:
        return GL_LINES;
    case PrimitiveTopology::TriangleStrip:
        return GL_TRIANGLE_STRIP;
    }
    return GL_TRIANGLES;
}

// ---------------------------------------------------------------------------
// Gl46Buffer — Immutable DSA storage + persistent mapping
// ---------------------------------------------------------------------------
class Gl46Buffer final : public IBuffer
{
public:
    Gl46Buffer(BufferDesc desc, const void* initialData, bool debugLabels) : m_desc(std::move(desc))
    {
        if (m_desc.size == 0) {
            throw std::runtime_error("Gl46Buffer: zero-size buffer rejected");
        }

        glCreateBuffers(1, &m_handle);
        if (m_handle == 0) {
            throw std::runtime_error("Gl46Buffer: glCreateBuffers returned 0");
        }

        GLbitfield flags = 0;
        switch (m_desc.memoryAccess) {
        case MemoryAccess::GpuOnly:
            if (initialData == nullptr) {
                flags |= static_cast<GLbitfield>(GL_DYNAMIC_STORAGE_BIT);
            }
            break;
        case MemoryAccess::CpuToGpuDynamic:
            flags |= static_cast<GLbitfield>(GL_DYNAMIC_STORAGE_BIT);
            break;
        case MemoryAccess::CpuToGpuPersistent:
            flags |= static_cast<GLbitfield>(GL_DYNAMIC_STORAGE_BIT) |
                     static_cast<GLbitfield>(GL_MAP_WRITE_BIT) |
                     static_cast<GLbitfield>(GL_MAP_PERSISTENT_BIT) |
                     static_cast<GLbitfield>(GL_MAP_COHERENT_BIT);
            break;
        case MemoryAccess::CpuReadback:
            flags |= static_cast<GLbitfield>(GL_DYNAMIC_STORAGE_BIT) |
                     static_cast<GLbitfield>(GL_MAP_READ_BIT) |
                     static_cast<GLbitfield>(GL_CLIENT_STORAGE_BIT);
            break;
        }

        glNamedBufferStorage(m_handle, static_cast<GLsizeiptr>(m_desc.size), initialData, flags);

        if (m_desc.memoryAccess == MemoryAccess::CpuToGpuPersistent) {
            const GLbitfield mapFlags = static_cast<GLbitfield>(GL_MAP_WRITE_BIT) |
                                        static_cast<GLbitfield>(GL_MAP_PERSISTENT_BIT) |
                                        static_cast<GLbitfield>(GL_MAP_COHERENT_BIT);
            m_mapped =
                glMapNamedBufferRange(m_handle, 0, static_cast<GLsizeiptr>(m_desc.size), mapFlags);
            if (m_mapped == nullptr) {
                glDeleteBuffers(1, &m_handle);
                m_handle = 0;
                throw std::runtime_error("Gl46Buffer: persistent glMapNamedBufferRange failed");
            }
        }

        labelObject(GL_BUFFER, m_handle, m_desc.debugName, debugLabels);
    }

    ~Gl46Buffer() override
    {
        if (m_handle != 0) {
            if (m_mapped != nullptr) {
                glUnmapNamedBuffer(m_handle);
                m_mapped = nullptr;
            }
            glDeleteBuffers(1, &m_handle);
            m_handle = 0;
        }
    }

    Gl46Buffer(const Gl46Buffer&) = delete;
    Gl46Buffer& operator=(const Gl46Buffer&) = delete;
    Gl46Buffer(Gl46Buffer&&) = delete;
    Gl46Buffer& operator=(Gl46Buffer&&) = delete;

    std::uint32_t nativeHandle() const noexcept override
    {
        return m_handle;
    }
    const std::string& debugName() const noexcept override
    {
        return m_desc.debugName;
    }
    const BufferDesc& desc() const noexcept override
    {
        return m_desc;
    }
    void* mappedPtr() noexcept override
    {
        return m_mapped;
    }
    const void* mappedPtr() const noexcept override
    {
        return m_mapped;
    }

    void upload(std::size_t offset, std::size_t byteSize, const void* data) override
    {
        if (byteSize == 0 || data == nullptr) {
            return;
        }
        if (offset + byteSize > m_desc.size) {
            throw std::runtime_error("Gl46Buffer::upload: out of bounds");
        }
        if (m_mapped != nullptr) {
            std::memcpy(static_cast<std::uint8_t*>(m_mapped) + offset, data, byteSize);
        } else {
            glNamedBufferSubData(m_handle, static_cast<GLintptr>(offset),
                                 static_cast<GLsizeiptr>(byteSize), data);
        }
    }

    void download(std::size_t offset, std::size_t byteSize, void* outData) const override
    {
        if (byteSize == 0 || outData == nullptr) {
            return;
        }
        if (offset + byteSize > m_desc.size) {
            throw std::runtime_error("Gl46Buffer::download: out of bounds");
        }
        glGetNamedBufferSubData(m_handle, static_cast<GLintptr>(offset),
                                static_cast<GLsizeiptr>(byteSize), outData);
    }

private:
    BufferDesc m_desc;
    GLuint m_handle = 0;
    void* m_mapped = nullptr;
};

// ---------------------------------------------------------------------------
// Gl46Texture — Immutable DSA storage + compressed/uncompressed upload
// ---------------------------------------------------------------------------
class Gl46Texture final : public ITexture
{
public:
    Gl46Texture(TextureDesc desc, const void* initialData, std::size_t initialByteSize,
                bool debugLabels)
        : m_desc(std::move(desc)), m_mapping(mapTextureFormat(m_desc.format))
    {
        if (m_desc.width == 0 || m_desc.height == 0 || m_desc.width > kMaxDimension ||
            m_desc.height > kMaxDimension) {
            throw std::runtime_error("Gl46Texture: invalid dimensions");
        }

        const GLenum target = glTarget(m_desc.dimension);
        glCreateTextures(target, 1, &m_handle);
        if (m_handle == 0) {
            throw std::runtime_error("Gl46Texture: glCreateTextures returned 0");
        }

        const GLsizei w = static_cast<GLsizei>(m_desc.width);
        const GLsizei h = static_cast<GLsizei>(m_desc.height);
        const GLsizei mips = static_cast<GLsizei>(std::max(1u, m_desc.mipLevels));

        switch (m_desc.dimension) {
        case TextureDimension::Tex2D:
        case TextureDimension::TexCube:
            glTextureStorage2D(m_handle, mips, m_mapping.internalFormat, w, h);
            break;
        case TextureDimension::Tex2DArray:
            glTextureStorage3D(m_handle, mips, m_mapping.internalFormat, w, h,
                               static_cast<GLsizei>(std::max(1u, m_desc.arrayLayers)));
            break;
        case TextureDimension::Tex2DMultisample:
            glTextureStorage2DMultisample(m_handle,
                                          static_cast<GLsizei>(std::max(2u, m_desc.samples)),
                                          m_mapping.internalFormat, w, h, GL_TRUE);
            break;
        }

        // Sensible default filtering directly on the texture object in case a
        // unit has no sampler object bound.
        if (m_desc.dimension != TextureDimension::Tex2DMultisample) {
            const GLint minFilter = isDepthFormat(m_desc.format)
                                        ? GL_NEAREST
                                        : (mips > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
            const GLint magFilter = isDepthFormat(m_desc.format) ? GL_NEAREST : GL_LINEAR;
            glTextureParameteri(m_handle, GL_TEXTURE_MIN_FILTER, minFilter);
            glTextureParameteri(m_handle, GL_TEXTURE_MAG_FILTER, magFilter);
            glTextureParameteri(m_handle, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTextureParameteri(m_handle, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTextureParameteri(m_handle, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
            glTextureParameteri(m_handle, GL_TEXTURE_MAX_LEVEL, mips - 1);
        }

        labelObject(GL_TEXTURE, m_handle, m_desc.debugName, debugLabels);

        if (initialData != nullptr) {
            if (m_mapping.compressed) {
                uploadCompressedMip(0, 0, initialData, initialByteSize);
            } else {
                uploadMip(0, 0, initialData, initialByteSize);
            }
        }
    }

    ~Gl46Texture() override
    {
        if (m_handle != 0) {
            glDeleteTextures(1, &m_handle);
            m_handle = 0;
        }
    }

    Gl46Texture(const Gl46Texture&) = delete;
    Gl46Texture& operator=(const Gl46Texture&) = delete;
    Gl46Texture(Gl46Texture&&) = delete;
    Gl46Texture& operator=(Gl46Texture&&) = delete;

    std::uint32_t nativeHandle() const noexcept override
    {
        return m_handle;
    }
    const std::string& debugName() const noexcept override
    {
        return m_desc.debugName;
    }
    const TextureDesc& desc() const noexcept override
    {
        return m_desc;
    }

    void uploadMip(std::uint32_t mipLevel, std::uint32_t arrayLayer, const void* data,
                   std::size_t /*byteSize*/) override
    {
        if (data == nullptr || mipLevel >= m_desc.mipLevels) {
            return;
        }
        const GLsizei mipW = static_cast<GLsizei>(std::max(1u, m_desc.width >> mipLevel));
        const GLsizei mipH = static_cast<GLsizei>(std::max(1u, m_desc.height >> mipLevel));
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);

        if (m_desc.dimension == TextureDimension::Tex2D) {
            glTextureSubImage2D(m_handle, static_cast<GLint>(mipLevel), 0, 0, mipW, mipH,
                                m_mapping.baseFormat, m_mapping.pixelType, data);
        } else if (m_desc.dimension == TextureDimension::Tex2DArray ||
                   m_desc.dimension == TextureDimension::TexCube) {
            glTextureSubImage3D(m_handle, static_cast<GLint>(mipLevel), 0, 0,
                                static_cast<GLint>(arrayLayer), mipW, mipH, 1, m_mapping.baseFormat,
                                m_mapping.pixelType, data);
        }
    }

    void uploadCompressedMip(std::uint32_t mipLevel, std::uint32_t arrayLayer, const void* data,
                             std::size_t byteSize) override
    {
        if (data == nullptr || byteSize == 0 || mipLevel >= m_desc.mipLevels) {
            return;
        }
        const GLsizei mipW = static_cast<GLsizei>(std::max(1u, m_desc.width >> mipLevel));
        const GLsizei mipH = static_cast<GLsizei>(std::max(1u, m_desc.height >> mipLevel));

        if (m_desc.dimension == TextureDimension::Tex2D) {
            glCompressedTextureSubImage2D(m_handle, static_cast<GLint>(mipLevel), 0, 0, mipW, mipH,
                                          m_mapping.internalFormat, static_cast<GLsizei>(byteSize),
                                          data);
        } else if (m_desc.dimension == TextureDimension::Tex2DArray ||
                   m_desc.dimension == TextureDimension::TexCube) {
            glCompressedTextureSubImage3D(
                m_handle, static_cast<GLint>(mipLevel), 0, 0, static_cast<GLint>(arrayLayer), mipW,
                mipH, 1, m_mapping.internalFormat, static_cast<GLsizei>(byteSize), data);
        }
    }

    void generateMipmaps() override
    {
        if (m_desc.mipLevels > 1 && !m_mapping.compressed &&
            m_desc.dimension != TextureDimension::Tex2DMultisample) {
            glGenerateTextureMipmap(m_handle);
        }
    }

    GLenum internalFormat() const noexcept
    {
        return m_mapping.internalFormat;
    }

private:
    static GLenum glTarget(TextureDimension dim) noexcept
    {
        switch (dim) {
        case TextureDimension::Tex2D:
            return GL_TEXTURE_2D;
        case TextureDimension::Tex2DArray:
            return GL_TEXTURE_2D_ARRAY;
        case TextureDimension::TexCube:
            return GL_TEXTURE_CUBE_MAP;
        case TextureDimension::Tex2DMultisample:
            return GL_TEXTURE_2D_MULTISAMPLE;
        }
        return GL_TEXTURE_2D;
    }

    TextureDesc m_desc;
    GlFormatMapping m_mapping;
    GLuint m_handle = 0;
};

// ---------------------------------------------------------------------------
// Gl46Sampler — DSA sampler object
// ---------------------------------------------------------------------------
class Gl46Sampler final : public ISampler
{
public:
    Gl46Sampler(SamplerDesc desc, float maxHwAniso, bool debugLabels) : m_desc(std::move(desc))
    {
        glCreateSamplers(1, &m_handle);
        if (m_handle == 0) {
            throw std::runtime_error("Gl46Sampler: glCreateSamplers returned 0");
        }

        GLint minFilter = GL_LINEAR;
        if (!m_desc.useMipmaps) {
            minFilter = (m_desc.minFilter == FilterMode::Nearest) ? GL_NEAREST : GL_LINEAR;
        } else if (m_desc.minFilter == FilterMode::Nearest) {
            minFilter = (m_desc.mipFilter == FilterMode::Nearest) ? GL_NEAREST_MIPMAP_NEAREST
                                                                  : GL_NEAREST_MIPMAP_LINEAR;
        } else {
            minFilter = (m_desc.mipFilter == FilterMode::Nearest) ? GL_LINEAR_MIPMAP_NEAREST
                                                                  : GL_LINEAR_MIPMAP_LINEAR;
        }
        const GLint magFilter = (m_desc.magFilter == FilterMode::Nearest) ? GL_NEAREST : GL_LINEAR;

        glSamplerParameteri(m_handle, GL_TEXTURE_MIN_FILTER, minFilter);
        glSamplerParameteri(m_handle, GL_TEXTURE_MAG_FILTER, magFilter);
        glSamplerParameteri(m_handle, GL_TEXTURE_WRAP_S,
                            static_cast<GLint>(mapWrapMode(m_desc.wrapU)));
        glSamplerParameteri(m_handle, GL_TEXTURE_WRAP_T,
                            static_cast<GLint>(mapWrapMode(m_desc.wrapV)));
        glSamplerParameteri(m_handle, GL_TEXTURE_WRAP_R,
                            static_cast<GLint>(mapWrapMode(m_desc.wrapW)));
        glSamplerParameterfv(m_handle, GL_TEXTURE_BORDER_COLOR, m_desc.borderColor.data());
        glSamplerParameterf(m_handle, GL_TEXTURE_MIN_LOD, m_desc.minLod);
        glSamplerParameterf(m_handle, GL_TEXTURE_MAX_LOD, m_desc.maxLod);

        if (maxHwAniso > 1.0f && m_desc.maxAnisotropy > 1.0f) {
            const float aniso = std::min(m_desc.maxAnisotropy, maxHwAniso);
            glSamplerParameterf(m_handle, GL_TEXTURE_MAX_ANISOTROPY, aniso);
        }

        if (m_desc.compareEnable) {
            glSamplerParameteri(m_handle, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
            glSamplerParameteri(m_handle, GL_TEXTURE_COMPARE_FUNC,
                                static_cast<GLint>(mapCompareOp(m_desc.compareOp)));
        } else {
            glSamplerParameteri(m_handle, GL_TEXTURE_COMPARE_MODE, GL_NONE);
        }

        labelObject(GL_SAMPLER, m_handle, m_desc.debugName, debugLabels);
    }

    ~Gl46Sampler() override
    {
        if (m_handle != 0) {
            glDeleteSamplers(1, &m_handle);
            m_handle = 0;
        }
    }

    Gl46Sampler(const Gl46Sampler&) = delete;
    Gl46Sampler& operator=(const Gl46Sampler&) = delete;
    Gl46Sampler(Gl46Sampler&&) = delete;
    Gl46Sampler& operator=(Gl46Sampler&&) = delete;

    std::uint32_t nativeHandle() const noexcept override
    {
        return m_handle;
    }
    const std::string& debugName() const noexcept override
    {
        return m_desc.debugName;
    }
    const SamplerDesc& desc() const noexcept override
    {
        return m_desc;
    }

private:
    SamplerDesc m_desc;
    GLuint m_handle = 0;
};

// ---------------------------------------------------------------------------
// Gl46ShaderProgram — Compile, Link & Program Interface Reflection (M3-02)
// ---------------------------------------------------------------------------
GLuint compileStage(GLenum stageType, const std::string& source, const std::string& debugName)
{
    GLuint shader = glCreateShader(stageType);
    const char* srcPtr = source.c_str();
    const GLint len = static_cast<GLint>(source.size());
    glShaderSource(shader, 1, &srcPtr, &len);
    glCompileShader(shader);

    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok != GL_TRUE) {
        GLint logLen = 0;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &logLen);
        std::string infoLog(static_cast<std::size_t>(std::max(1, logLen)), '\0');
        glGetShaderInfoLog(shader, std::max(1, logLen), nullptr, infoLog.data());
        glDeleteShader(shader);
        throw std::runtime_error("Gl46ShaderProgram compile failed (" + debugName + "):\n" +
                                 infoLog);
    }
    return shader;
}

ShaderReflection reflectProgram(GLuint program)
{
    ShaderReflection refl;

    // 1. Standalone (default-block) uniforms
    GLint numUniforms = 0;
    glGetProgramInterfaceiv(program, GL_UNIFORM, GL_ACTIVE_RESOURCES, &numUniforms);
    const std::array<GLenum, 4> uniformProps = {GL_BLOCK_INDEX, GL_LOCATION, GL_TYPE,
                                                GL_ARRAY_SIZE};
    for (GLint i = 0; i < numUniforms; ++i) {
        std::array<GLint, 4> vals{};
        glGetProgramResourceiv(program, GL_UNIFORM, static_cast<GLuint>(i), 4, uniformProps.data(),
                               4, nullptr, vals.data());
        if (vals[0] != -1 || vals[1] < 0) {
            continue; // inside a named UBO or built-in without location
        }
        std::array<char, 256> nameBuf{};
        GLsizei len = 0;
        glGetProgramResourceName(program, GL_UNIFORM, static_cast<GLuint>(i),
                                 static_cast<GLsizei>(nameBuf.size()), &len, nameBuf.data());
        std::string name(nameBuf.data(), static_cast<std::size_t>(len));
        // Strip trailing "[0]" on array uniforms so both "uArr" and "uArr[0]" resolve cleanly.
        if (name.size() > 3 && name.compare(name.size() - 3, 3, "[0]") == 0) {
            const std::string base = name.substr(0, name.size() - 3);
            refl.uniforms[base] =
                UniformInfo{base, vals[1], static_cast<std::uint32_t>(vals[2]), vals[3]};
        }
        refl.uniforms[name] =
            UniformInfo{name, vals[1], static_cast<std::uint32_t>(vals[2]), vals[3]};
    }

    // 2. Uniform blocks (UBOs)
    GLint numUbos = 0;
    glGetProgramInterfaceiv(program, GL_UNIFORM_BLOCK, GL_ACTIVE_RESOURCES, &numUbos);
    const std::array<GLenum, 2> blockProps = {GL_BUFFER_BINDING, GL_BUFFER_DATA_SIZE};
    for (GLint i = 0; i < numUbos; ++i) {
        std::array<GLint, 2> vals{};
        glGetProgramResourceiv(program, GL_UNIFORM_BLOCK, static_cast<GLuint>(i), 2,
                               blockProps.data(), 2, nullptr, vals.data());
        std::array<char, 256> nameBuf{};
        GLsizei len = 0;
        glGetProgramResourceName(program, GL_UNIFORM_BLOCK, static_cast<GLuint>(i),
                                 static_cast<GLsizei>(nameBuf.size()), &len, nameBuf.data());
        std::string name(nameBuf.data(), static_cast<std::size_t>(len));
        refl.uniformBlocks[name] = UniformBlockInfo{name, static_cast<std::uint32_t>(i),
                                                    static_cast<std::uint32_t>(vals[0]),
                                                    static_cast<std::size_t>(vals[1])};
    }

    // 3. Shader storage blocks (SSBOs)
    GLint numSsbos = 0;
    glGetProgramInterfaceiv(program, GL_SHADER_STORAGE_BLOCK, GL_ACTIVE_RESOURCES, &numSsbos);
    for (GLint i = 0; i < numSsbos; ++i) {
        std::array<GLint, 2> vals{};
        glGetProgramResourceiv(program, GL_SHADER_STORAGE_BLOCK, static_cast<GLuint>(i), 2,
                               blockProps.data(), 2, nullptr, vals.data());
        std::array<char, 256> nameBuf{};
        GLsizei len = 0;
        glGetProgramResourceName(program, GL_SHADER_STORAGE_BLOCK, static_cast<GLuint>(i),
                                 static_cast<GLsizei>(nameBuf.size()), &len, nameBuf.data());
        std::string name(nameBuf.data(), static_cast<std::size_t>(len));
        refl.storageBlocks[name] = StorageBlockInfo{name, static_cast<std::uint32_t>(i),
                                                    static_cast<std::uint32_t>(vals[0]),
                                                    static_cast<std::size_t>(vals[1])};
    }

    return refl;
}

class Gl46ShaderProgram final : public IShaderProgram
{
public:
    Gl46ShaderProgram(const ShaderProgramDesc& desc, bool debugLabels)
        : m_debugName(desc.debugName), m_isCompute(!desc.computeSource.empty())
    {
        m_program = glCreateProgram();
        if (m_program == 0) {
            throw std::runtime_error("Gl46ShaderProgram: glCreateProgram returned 0");
        }

        std::vector<GLuint> stages;
        try {
            if (m_isCompute) {
                stages.push_back(
                    compileStage(GL_COMPUTE_SHADER, desc.computeSource, desc.debugName + ".comp"));
            } else {
                if (desc.vertexSource.empty() || desc.fragmentSource.empty()) {
                    throw std::runtime_error("Gl46ShaderProgram: graphics program missing stage");
                }
                stages.push_back(
                    compileStage(GL_VERTEX_SHADER, desc.vertexSource, desc.debugName + ".vert"));
                if (!desc.geometrySource.empty()) {
                    stages.push_back(compileStage(GL_GEOMETRY_SHADER, desc.geometrySource,
                                                  desc.debugName + ".geom"));
                }
                stages.push_back(compileStage(GL_FRAGMENT_SHADER, desc.fragmentSource,
                                              desc.debugName + ".frag"));
            }

            for (const GLuint s : stages) {
                glAttachShader(m_program, s);
            }
            glLinkProgram(m_program);

            GLint linked = GL_FALSE;
            glGetProgramiv(m_program, GL_LINK_STATUS, &linked);
            for (const GLuint s : stages) {
                glDetachShader(m_program, s);
                glDeleteShader(s);
            }
            stages.clear();

            if (linked != GL_TRUE) {
                GLint logLen = 0;
                glGetProgramiv(m_program, GL_INFO_LOG_LENGTH, &logLen);
                std::string infoLog(static_cast<std::size_t>(std::max(1, logLen)), '\0');
                glGetProgramInfoLog(m_program, std::max(1, logLen), nullptr, infoLog.data());
                throw std::runtime_error("Gl46ShaderProgram link failed (" + desc.debugName +
                                         "):\n" + infoLog);
            }
        } catch (...) {
            for (const GLuint s : stages) {
                glDeleteShader(s);
            }
            glDeleteProgram(m_program);
            m_program = 0;
            throw;
        }

        labelObject(GL_PROGRAM, m_program, m_debugName, debugLabels);
        m_reflection = reflectProgram(m_program);
    }

    ~Gl46ShaderProgram() override
    {
        if (m_program != 0) {
            glDeleteProgram(m_program);
            m_program = 0;
        }
    }

    Gl46ShaderProgram(const Gl46ShaderProgram&) = delete;
    Gl46ShaderProgram& operator=(const Gl46ShaderProgram&) = delete;
    Gl46ShaderProgram(Gl46ShaderProgram&&) = delete;
    Gl46ShaderProgram& operator=(Gl46ShaderProgram&&) = delete;

    std::uint32_t nativeHandle() const noexcept override
    {
        return m_program;
    }
    const std::string& debugName() const noexcept override
    {
        return m_debugName;
    }
    bool isCompute() const noexcept override
    {
        return m_isCompute;
    }
    const ShaderReflection& reflection() const noexcept override
    {
        return m_reflection;
    }

private:
    std::string m_debugName;
    bool m_isCompute = false;
    GLuint m_program = 0;
    ShaderReflection m_reflection;
};

// ---------------------------------------------------------------------------
// Gl46Pipeline — Encapsulates DSA VAO layout + immutable raster/depth/blend state
// ---------------------------------------------------------------------------
class Gl46Pipeline final : public IPipeline
{
public:
    Gl46Pipeline(GraphicsPipelineDesc desc, bool debugLabels)
        : m_isCompute(false), m_graphics(std::move(desc))
    {
        if (!m_graphics.shader || m_graphics.shader->isCompute()) {
            throw std::runtime_error("Gl46Pipeline: invalid shader for graphics pipeline");
        }
        glCreateVertexArrays(1, &m_vao);
        if (m_vao == 0) {
            throw std::runtime_error("Gl46Pipeline: glCreateVertexArrays returned 0");
        }

        for (const VertexBinding& binding : m_graphics.vertexLayout.bindings) {
            glVertexArrayBindingDivisor(m_vao, binding.binding, binding.perInstance ? 1u : 0u);
        }

        for (const VertexAttribute& attr : m_graphics.vertexLayout.attributes) {
            glEnableVertexArrayAttrib(m_vao, attr.location);
            switch (attr.format) {
            case VertexFormat::Float:
                glVertexArrayAttribFormat(m_vao, attr.location, 1, GL_FLOAT, GL_FALSE, attr.offset);
                break;
            case VertexFormat::Float2:
                glVertexArrayAttribFormat(m_vao, attr.location, 2, GL_FLOAT, GL_FALSE, attr.offset);
                break;
            case VertexFormat::Float3:
                glVertexArrayAttribFormat(m_vao, attr.location, 3, GL_FLOAT, GL_FALSE, attr.offset);
                break;
            case VertexFormat::Float4:
                glVertexArrayAttribFormat(m_vao, attr.location, 4, GL_FLOAT, GL_FALSE, attr.offset);
                break;
            case VertexFormat::UByte4Norm:
                glVertexArrayAttribFormat(m_vao, attr.location, 4, GL_UNSIGNED_BYTE, GL_TRUE,
                                          attr.offset);
                break;
            case VertexFormat::Int4:
                glVertexArrayAttribIFormat(m_vao, attr.location, 4, GL_INT, attr.offset);
                break;
            case VertexFormat::UInt:
                glVertexArrayAttribIFormat(m_vao, attr.location, 1, GL_UNSIGNED_INT, attr.offset);
                break;
            }
            glVertexArrayAttribBinding(m_vao, attr.location, attr.binding);
        }

        labelObject(GL_VERTEX_ARRAY, m_vao, m_graphics.debugName, debugLabels);
    }

    explicit Gl46Pipeline(ComputePipelineDesc desc)
        : m_isCompute(true), m_compute(std::move(desc)),
          m_vao(m_compute.shader ? m_compute.shader->nativeHandle() : 0u)
    {
        if (!m_compute.shader || !m_compute.shader->isCompute()) {
            throw std::runtime_error("Gl46Pipeline: invalid shader for compute pipeline");
        }
    }

    ~Gl46Pipeline() override
    {
        if (!m_isCompute && m_vao != 0) {
            glDeleteVertexArrays(1, &m_vao);
            m_vao = 0;
        }
    }

    Gl46Pipeline(const Gl46Pipeline&) = delete;
    Gl46Pipeline& operator=(const Gl46Pipeline&) = delete;
    Gl46Pipeline(Gl46Pipeline&&) = delete;
    Gl46Pipeline& operator=(Gl46Pipeline&&) = delete;

    std::uint32_t nativeHandle() const noexcept override
    {
        return m_vao;
    }
    const std::string& debugName() const noexcept override
    {
        return m_isCompute ? m_compute.debugName : m_graphics.debugName;
    }
    bool isCompute() const noexcept override
    {
        return m_isCompute;
    }
    const GraphicsPipelineDesc& graphicsDesc() const noexcept override
    {
        return m_graphics;
    }
    const ComputePipelineDesc& computeDesc() const noexcept override
    {
        return m_compute;
    }
    IShaderProgram* shader() const noexcept override
    {
        return m_isCompute ? m_compute.shader.get() : m_graphics.shader.get();
    }

    std::uint32_t bindingStride(std::uint32_t bindingIndex) const noexcept
    {
        for (const VertexBinding& b : m_graphics.vertexLayout.bindings) {
            if (b.binding == bindingIndex) {
                return b.stride;
            }
        }
        return 0;
    }

private:
    bool m_isCompute = false;
    GraphicsPipelineDesc m_graphics;
    ComputePipelineDesc m_compute;
    GLuint m_vao = 0;
};

// ---------------------------------------------------------------------------
// Gl46Framebuffer — DSA FBO + attachment management + pixel readback
// ---------------------------------------------------------------------------
class Gl46Framebuffer final : public IFramebuffer
{
public:
    Gl46Framebuffer(FramebufferDesc desc, bool debugLabels) : m_desc(std::move(desc))
    {
        glCreateFramebuffers(1, &m_fbo);
        if (m_fbo == 0) {
            throw std::runtime_error("Gl46Framebuffer: glCreateFramebuffers returned 0");
        }

        std::vector<GLenum> drawBuffers;
        for (std::size_t i = 0; i < m_desc.colorAttachments.size(); ++i) {
            const FramebufferAttachment& att = m_desc.colorAttachments[i];
            if (!att.texture) {
                continue;
            }
            if (m_desc.width == 0) {
                m_desc.width = std::max(1u, att.texture->width() >> att.mipLevel);
                m_desc.height = std::max(1u, att.texture->height() >> att.mipLevel);
            }
            const GLenum attachmentEnum = static_cast<GLenum>(GL_COLOR_ATTACHMENT0 + i);
            attachTexture(attachmentEnum, att);
            drawBuffers.push_back(attachmentEnum);
        }

        if (drawBuffers.empty()) {
            glNamedFramebufferDrawBuffer(m_fbo, GL_NONE);
            glNamedFramebufferReadBuffer(m_fbo, GL_NONE);
        } else {
            glNamedFramebufferDrawBuffers(m_fbo, static_cast<GLsizei>(drawBuffers.size()),
                                          drawBuffers.data());
            glNamedFramebufferReadBuffer(m_fbo, GL_COLOR_ATTACHMENT0);
        }

        if (m_desc.hasDepth && m_desc.depthAttachment.texture) {
            if (m_desc.width == 0) {
                m_desc.width = std::max(1u, m_desc.depthAttachment.texture->width() >>
                                                m_desc.depthAttachment.mipLevel);
                m_desc.height = std::max(1u, m_desc.depthAttachment.texture->height() >>
                                                 m_desc.depthAttachment.mipLevel);
            }
            const GLenum depthEnum =
                m_desc.depthAttachment.texture->format() == TextureFormat::DEPTH24_STENCIL8
                    ? GL_DEPTH_STENCIL_ATTACHMENT
                    : GL_DEPTH_ATTACHMENT;
            attachTexture(depthEnum, m_desc.depthAttachment);
        }

        const GLenum status = glCheckNamedFramebufferStatus(m_fbo, GL_FRAMEBUFFER);
        m_complete = (status == GL_FRAMEBUFFER_COMPLETE);
        if (!m_complete) {
            GE_LOG_ERROR("Gl46Framebuffer incomplete (status=0x" << std::hex << status << std::dec
                                                                 << "): " << m_desc.debugName);
        }

        labelObject(GL_FRAMEBUFFER, m_fbo, m_desc.debugName, debugLabels);
    }

    ~Gl46Framebuffer() override
    {
        if (m_fbo != 0) {
            glDeleteFramebuffers(1, &m_fbo);
            m_fbo = 0;
        }
    }

    Gl46Framebuffer(const Gl46Framebuffer&) = delete;
    Gl46Framebuffer& operator=(const Gl46Framebuffer&) = delete;
    Gl46Framebuffer(Gl46Framebuffer&&) = delete;
    Gl46Framebuffer& operator=(Gl46Framebuffer&&) = delete;

    std::uint32_t nativeHandle() const noexcept override
    {
        return m_fbo;
    }
    const std::string& debugName() const noexcept override
    {
        return m_desc.debugName;
    }
    const FramebufferDesc& desc() const noexcept override
    {
        return m_desc;
    }
    bool complete() const noexcept override
    {
        return m_complete;
    }

    std::vector<std::uint8_t> readPixelsRGBA8(std::uint32_t attachmentIndex) const override
    {
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(m_desc.width) * m_desc.height *
                                         4u);
        GLint prevReadFbo = 0;
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevReadFbo);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, m_fbo);
        glNamedFramebufferReadBuffer(m_fbo,
                                     static_cast<GLenum>(GL_COLOR_ATTACHMENT0 + attachmentIndex));
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, static_cast<GLsizei>(m_desc.width), static_cast<GLsizei>(m_desc.height),
                     GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevReadFbo));
        return pixels;
    }

    std::vector<float> readPixelsRGBA32F(std::uint32_t attachmentIndex) const override
    {
        std::vector<float> pixels(static_cast<std::size_t>(m_desc.width) * m_desc.height * 4u);
        GLint prevReadFbo = 0;
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevReadFbo);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, m_fbo);
        glNamedFramebufferReadBuffer(m_fbo,
                                     static_cast<GLenum>(GL_COLOR_ATTACHMENT0 + attachmentIndex));
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        glReadPixels(0, 0, static_cast<GLsizei>(m_desc.width), static_cast<GLsizei>(m_desc.height),
                     GL_RGBA, GL_FLOAT, pixels.data());
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevReadFbo));
        return pixels;
    }

private:
    void attachTexture(GLenum attachmentPoint, const FramebufferAttachment& att)
    {
        const GLuint texId = att.texture->nativeHandle();
        const TextureDimension dim = att.texture->desc().dimension;
        if (att.attachSingleLayer || dim == TextureDimension::TexCube ||
            dim == TextureDimension::Tex2DArray) {
            if (att.attachSingleLayer) {
                glNamedFramebufferTextureLayer(m_fbo, attachmentPoint, texId,
                                               static_cast<GLint>(att.mipLevel),
                                               static_cast<GLint>(att.layer));
                return;
            }
        }
        glNamedFramebufferTexture(m_fbo, attachmentPoint, texId, static_cast<GLint>(att.mipLevel));
    }

    FramebufferDesc m_desc;
    GLuint m_fbo = 0;
    bool m_complete = false;
};

// ---------------------------------------------------------------------------
// Gl46TimerQuery — Double-buffered non-stalling GPU elapsed-time query
// ---------------------------------------------------------------------------
class Gl46TimerQuery final : public ITimerQuery
{
public:
    Gl46TimerQuery(std::string debugName, bool debugLabels) : m_name(std::move(debugName))
    {
        glCreateQueries(GL_TIME_ELAPSED, 2, m_queries.data());
        labelObject(GL_QUERY, m_queries[0], m_name + "[0]", debugLabels);
        labelObject(GL_QUERY, m_queries[1], m_name + "[1]", debugLabels);
    }

    ~Gl46TimerQuery() override
    {
        if (m_queries[0] != 0 || m_queries[1] != 0) {
            glDeleteQueries(2, m_queries.data());
            m_queries = {0, 0};
        }
    }

    Gl46TimerQuery(const Gl46TimerQuery&) = delete;
    Gl46TimerQuery& operator=(const Gl46TimerQuery&) = delete;
    Gl46TimerQuery(Gl46TimerQuery&&) = delete;
    Gl46TimerQuery& operator=(Gl46TimerQuery&&) = delete;

    std::uint32_t nativeHandle() const noexcept override
    {
        return m_queries[m_writeIdx];
    }
    const std::string& debugName() const noexcept override
    {
        return m_name;
    }

    void begin() override
    {
        // Harvest previous query slot if ready before starting new measurement
        const std::size_t readIdx = 1u - m_writeIdx;
        if (m_issued[readIdx]) {
            GLint ready = 0;
            glGetQueryObjectiv(m_queries[readIdx], GL_QUERY_RESULT_AVAILABLE, &ready);
            if (ready != 0) {
                GLuint64 ns = 0;
                glGetQueryObjectui64v(m_queries[readIdx], GL_QUERY_RESULT, &ns);
                m_lastMs = static_cast<double>(ns) / 1e6;
            }
        }
        glBeginQuery(GL_TIME_ELAPSED, m_queries[m_writeIdx]);
    }

    void end() override
    {
        glEndQuery(GL_TIME_ELAPSED);
        m_issued[m_writeIdx] = true;
        m_writeIdx = 1u - m_writeIdx;
    }

    double elapsedMilliseconds() const override
    {
        const std::size_t readIdx = m_writeIdx;
        if (m_issued[readIdx]) {
            GLint ready = 0;
            glGetQueryObjectiv(m_queries[readIdx], GL_QUERY_RESULT_AVAILABLE, &ready);
            if (ready != 0) {
                GLuint64 ns = 0;
                glGetQueryObjectui64v(m_queries[readIdx], GL_QUERY_RESULT, &ns);
                m_lastMs = static_cast<double>(ns) / 1e6;
            }
        }
        return m_lastMs;
    }

private:
    std::string m_name;
    std::array<GLuint, 2> m_queries{0, 0};
    std::array<bool, 2> m_issued{false, false};
    std::size_t m_writeIdx = 0;
    mutable double m_lastMs = 0.0;
};

// ---------------------------------------------------------------------------
// Gl46StateCache & Immediate CommandList
// ---------------------------------------------------------------------------
struct BoundBufferRange {
    std::uint64_t bufferUid = 0;
    std::size_t offset = 0;
    std::size_t range = 0;

    bool operator==(const BoundBufferRange& o) const noexcept
    {
        return bufferUid == o.bufferUid && offset == o.offset && range == o.range;
    }
};

struct BoundTextureUnit {
    std::uint64_t textureUid = 0;
    std::uint64_t samplerUid = 0;

    bool operator==(const BoundTextureUnit& o) const noexcept
    {
        return textureUid == o.textureUid && samplerUid == o.samplerUid;
    }
};

class Gl46CommandList final : public ICommandList
{
public:
    Gl46CommandList(StateCacheStats* stats, const bool* errorCheckFlag, bool debugGroupsSupported)
        : m_stats(stats), m_errorChecking(errorCheckFlag), m_debugGroups(debugGroupsSupported)
    {
        invalidate();
    }

    void invalidate() noexcept
    {
        m_initialized = false;
        m_boundFboUid = 0xFFFFFFFFFFFFFFFFull;
        m_boundPipelineUid = 0xFFFFFFFFFFFFFFFFull;
        m_boundProgramUid = 0xFFFFFFFFFFFFFFFFull;
        m_boundProgramHandle = 0xFFFFFFFFu;
        m_boundVaoUid = 0xFFFFFFFFFFFFFFFFull;
        m_boundVbVaoUid = 0;
        m_boundVbUid = 0;
        m_boundVbOffset = 0;
        m_boundVbStride = 0;
        m_boundIbVaoUid = 0;
        m_boundIbUid = 0;
        m_currentPipeline = nullptr;
        m_indexType = GL_UNSIGNED_INT;
        m_topology = GL_TRIANGLES;
        m_ubos.fill({});
        m_ssbos.fill({});
        m_texUnits.fill({});
    }

    void beginRenderPass(const RenderPassClearDesc& desc) override
    {
        const GLuint fboId = desc.framebuffer != nullptr ? desc.framebuffer->nativeHandle() : 0u;
        const std::uint64_t fboUid =
            desc.framebuffer != nullptr ? desc.framebuffer->resourceUid() : 0ull;
        if (m_boundFboUid == fboUid) {
            ++m_stats->fboCacheHits;
        } else {
            glBindFramebuffer(GL_FRAMEBUFFER, fboId);
            m_boundFboUid = fboUid;
            ++m_stats->fboBinds;
        }

        setSrgbFramebuffer(desc.srgbFramebuffer);

        const std::uint32_t w =
            desc.width > 0 ? desc.width : (desc.framebuffer ? desc.framebuffer->width() : 0u);
        const std::uint32_t h =
            desc.height > 0 ? desc.height : (desc.framebuffer ? desc.framebuffer->height() : 0u);
        if (w > 0 && h > 0) {
            setViewport(Viewport{0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h)});
        }

        GLbitfield clearMask = 0;
        if (desc.colorLoadOp == LoadOp::Clear) {
            // Ensure color write mask is enabled before glClear!
            setColorWriteMask(true, true, true, true);
            glClearColor(desc.clearColor.r, desc.clearColor.g, desc.clearColor.b,
                         desc.clearColor.a);
            clearMask |= static_cast<GLbitfield>(GL_COLOR_BUFFER_BIT);
        }
        if (desc.depthLoadOp == LoadOp::Clear) {
            // Ensure depth write is enabled before glClear!
            setDepthWrite(true);
            glClearDepth(static_cast<double>(desc.clearDepth));
            clearMask |= static_cast<GLbitfield>(GL_DEPTH_BUFFER_BIT);
        }
        if (clearMask != 0) {
            if (m_scissorEnabled) {
                glDisable(GL_SCISSOR_TEST);
                m_scissorEnabled = false;
                ++m_stats->stateChanges;
            }
            glClear(clearMask);
        }
        checkGlError("beginRenderPass");
    }

    void endRenderPass() override {}

    void setViewport(const Viewport& vp) override
    {
        if (m_initialized && m_viewport.x == vp.x && m_viewport.y == vp.y &&
            m_viewport.width == vp.width && m_viewport.height == vp.height) {
            ++m_stats->stateCacheHits;
            return;
        }
        glViewport(static_cast<GLint>(vp.x), static_cast<GLint>(vp.y),
                   static_cast<GLsizei>(vp.width), static_cast<GLsizei>(vp.height));
        m_viewport = vp;
        ++m_stats->stateChanges;
    }

    void setScissor(const ScissorRect& rect) override
    {
        glScissor(rect.x, rect.y, static_cast<GLsizei>(rect.width),
                  static_cast<GLsizei>(rect.height));
        ++m_stats->stateChanges;
    }

    void bindPipeline(const IPipeline* pipeline) override
    {
        if (pipeline == nullptr) {
            return;
        }
        const auto* glPipe = static_cast<const Gl46Pipeline*>(pipeline);
        if (m_boundPipelineUid == glPipe->resourceUid() &&
            m_boundProgramUid == glPipe->shader()->resourceUid()) {
            ++m_stats->pipelineCacheHits;
            return;
        }
        m_currentPipeline = glPipe;
        m_boundPipelineUid = glPipe->resourceUid();
        ++m_stats->pipelineBinds;

        const GLuint program = glPipe->shader()->nativeHandle();
        const std::uint64_t progUid = glPipe->shader()->resourceUid();
        if (m_boundProgramUid == progUid) {
            ++m_stats->stateCacheHits;
        } else {
            glUseProgram(program);
            m_boundProgramUid = progUid;
            m_boundProgramHandle = program;
            ++m_stats->stateChanges;
        }

        if (glPipe->isCompute()) {
            return;
        }

        const GLuint vao = glPipe->nativeHandle();
        if (m_boundVaoUid == glPipe->resourceUid()) {
            ++m_stats->stateCacheHits;
        } else {
            glBindVertexArray(vao);
            m_boundVaoUid = glPipe->resourceUid();
            ++m_stats->stateChanges;
        }

        const GraphicsPipelineDesc& gd = glPipe->graphicsDesc();
        m_topology = mapTopology(gd.topology);
        applyRasterState(gd.raster);
        applyDepthState(gd.depthStencil);
        applyBlendState(gd.blend);
        setSrgbFramebuffer(gd.framebufferSrgb);
        m_initialized = true;
        checkGlError("bindPipeline");
    }

    void bindVertexBuffer(std::uint32_t binding, const IBuffer* buffer, std::size_t offset,
                          std::uint32_t stride) override
    {
        if (buffer == nullptr || m_currentPipeline == nullptr || m_currentPipeline->isCompute()) {
            return;
        }
        const std::uint32_t actualStride =
            stride > 0 ? stride : m_currentPipeline->bindingStride(binding);
        if (binding == 0 && m_boundVbVaoUid == m_currentPipeline->resourceUid() &&
            m_boundVbUid == buffer->resourceUid() && m_boundVbOffset == offset &&
            m_boundVbStride == actualStride) {
            ++m_stats->resourceCacheHits;
            return;
        }
        glVertexArrayVertexBuffer(m_currentPipeline->nativeHandle(), binding,
                                  buffer->nativeHandle(), static_cast<GLintptr>(offset),
                                  static_cast<GLsizei>(actualStride));
        if (binding == 0) {
            m_boundVbVaoUid = m_currentPipeline->resourceUid();
            m_boundVbUid = buffer->resourceUid();
            m_boundVbOffset = offset;
            m_boundVbStride = actualStride;
        }
        ++m_stats->resourceBinds;
        checkGlError("bindVertexBuffer");
    }

    void bindIndexBuffer(const IBuffer* buffer, IndexType indexType) override
    {
        if (buffer == nullptr || m_currentPipeline == nullptr || m_currentPipeline->isCompute()) {
            return;
        }
        const GLenum newIdxType =
            (indexType == IndexType::UInt16) ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
        if (m_boundIbVaoUid == m_currentPipeline->resourceUid() &&
            m_boundIbUid == buffer->resourceUid() && m_indexType == newIdxType) {
            ++m_stats->resourceCacheHits;
            return;
        }
        m_indexType = newIdxType;
        glVertexArrayElementBuffer(m_currentPipeline->nativeHandle(), buffer->nativeHandle());
        m_boundIbVaoUid = m_currentPipeline->resourceUid();
        m_boundIbUid = buffer->resourceUid();
        ++m_stats->resourceBinds;
        checkGlError("bindIndexBuffer");
    }

    void bindUniformBuffer(std::uint32_t slot, const IBuffer* buffer, std::size_t offset,
                           std::size_t range) override
    {
        const GLuint id = buffer != nullptr ? buffer->nativeHandle() : 0u;
        const std::uint64_t uid = buffer != nullptr ? buffer->resourceUid() : 0ull;
        const std::size_t actualRange =
            (buffer != nullptr && range == 0) ? (buffer->size() - offset) : range;
        const BoundBufferRange req{uid, offset, actualRange};
        if (slot < m_ubos.size() && m_ubos[slot] == req) {
            ++m_stats->resourceCacheHits;
            return;
        }
        if (slot < m_ubos.size()) {
            m_ubos[slot] = req;
        }
        if (id == 0) {
            glBindBufferBase(GL_UNIFORM_BUFFER, slot, 0);
        } else {
            glBindBufferRange(GL_UNIFORM_BUFFER, slot, id, static_cast<GLintptr>(offset),
                              static_cast<GLsizeiptr>(actualRange));
        }
        ++m_stats->resourceBinds;
        checkGlError("bindUniformBuffer");
    }

    void bindStorageBuffer(std::uint32_t slot, const IBuffer* buffer, std::size_t offset,
                           std::size_t range) override
    {
        const GLuint id = buffer != nullptr ? buffer->nativeHandle() : 0u;
        const std::uint64_t uid = buffer != nullptr ? buffer->resourceUid() : 0ull;
        const std::size_t actualRange =
            (buffer != nullptr && range == 0) ? (buffer->size() - offset) : range;
        const BoundBufferRange req{uid, offset, actualRange};
        if (slot < m_ssbos.size() && m_ssbos[slot] == req) {
            ++m_stats->resourceCacheHits;
            return;
        }
        if (slot < m_ssbos.size()) {
            m_ssbos[slot] = req;
        }
        if (id == 0) {
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, slot, 0);
        } else {
            glBindBufferRange(GL_SHADER_STORAGE_BUFFER, slot, id, static_cast<GLintptr>(offset),
                              static_cast<GLsizeiptr>(actualRange));
        }
        ++m_stats->resourceBinds;
        checkGlError("bindStorageBuffer");
    }

    void bindTexture(std::uint32_t unit, const ITexture* texture, const ISampler* sampler) override
    {
        const GLuint texId = texture != nullptr ? texture->nativeHandle() : 0u;
        const GLuint sampId = sampler != nullptr ? sampler->nativeHandle() : 0u;
        const BoundTextureUnit req{texture != nullptr ? texture->resourceUid() : 0ull,
                                   sampler != nullptr ? sampler->resourceUid() : 0ull};
        if (unit < m_texUnits.size() && m_texUnits[unit] == req) {
            ++m_stats->resourceCacheHits;
            return;
        }
        if (unit < m_texUnits.size()) {
            m_texUnits[unit] = req;
        }
        glBindTextureUnit(unit, texId);
        glBindSampler(unit, sampId);
        ++m_stats->resourceBinds;
        checkGlError("bindTexture");
    }

    void bindImageTexture(std::uint32_t unit, const ITexture* texture, std::uint32_t mipLevel,
                          bool layered, std::uint32_t layer, ImageAccess access,
                          TextureFormat format) override
    {
        const GLuint texId = texture != nullptr ? texture->nativeHandle() : 0u;
        GLenum glAccess = GL_READ_WRITE;
        if (access == ImageAccess::ReadOnly) {
            glAccess = GL_READ_ONLY;
        } else if (access == ImageAccess::WriteOnly) {
            glAccess = GL_WRITE_ONLY;
        }
        const GlFormatMapping mapping = mapTextureFormat(format);
        glBindImageTexture(unit, texId, static_cast<GLint>(mipLevel), layered ? GL_TRUE : GL_FALSE,
                           static_cast<GLint>(layer), glAccess, mapping.internalFormat);
        ++m_stats->resourceBinds;
        checkGlError("bindImageTexture");
    }

    void setUniformInt(std::int32_t location, std::int32_t value) override
    {
        if (location >= 0 && m_boundProgramHandle != 0xFFFFFFFFu) {
            glProgramUniform1i(m_boundProgramHandle, location, value);
        }
    }
    void setUniformFloat(std::int32_t location, float value) override
    {
        if (location >= 0 && m_boundProgramHandle != 0xFFFFFFFFu) {
            glProgramUniform1f(m_boundProgramHandle, location, value);
        }
    }
    void setUniformVec2(std::int32_t location, const glm::vec2& value) override
    {
        if (location >= 0 && m_boundProgramHandle != 0xFFFFFFFFu) {
            glProgramUniform2fv(m_boundProgramHandle, location, 1, glm::value_ptr(value));
        }
    }
    void setUniformVec3(std::int32_t location, const glm::vec3& value) override
    {
        if (location >= 0 && m_boundProgramHandle != 0xFFFFFFFFu) {
            glProgramUniform3fv(m_boundProgramHandle, location, 1, glm::value_ptr(value));
        }
    }
    void setUniformVec4(std::int32_t location, const glm::vec4& value) override
    {
        if (location >= 0 && m_boundProgramHandle != 0xFFFFFFFFu) {
            glProgramUniform4fv(m_boundProgramHandle, location, 1, glm::value_ptr(value));
        }
    }
    void setUniformMat4(std::int32_t location, const glm::mat4& value) override
    {
        if (location >= 0 && m_boundProgramHandle != 0xFFFFFFFFu) {
            glProgramUniformMatrix4fv(m_boundProgramHandle, location, 1, GL_FALSE,
                                      glm::value_ptr(value));
        }
    }

    void draw(std::uint32_t vertexCount, std::uint32_t instanceCount, std::uint32_t firstVertex,
              std::uint32_t firstInstance) override
    {
        if (vertexCount == 0 || instanceCount == 0) {
            return;
        }
        glDrawArraysInstancedBaseInstance(m_topology, static_cast<GLint>(firstVertex),
                                          static_cast<GLsizei>(vertexCount),
                                          static_cast<GLsizei>(instanceCount), firstInstance);
        checkGlError("draw");
    }

    void drawIndexed(std::uint32_t indexCount, std::uint32_t instanceCount,
                     std::size_t indexByteOffset, std::int32_t baseVertex,
                     std::uint32_t firstInstance) override
    {
        if (indexCount == 0 || instanceCount == 0) {
            return;
        }
        // NOLINTNEXTLINE(performance-no-int-to-ptr)
        const void* offsetPtr = reinterpret_cast<const void*>(indexByteOffset);
        glDrawElementsInstancedBaseVertexBaseInstance(
            m_topology, static_cast<GLsizei>(indexCount), m_indexType, offsetPtr,
            static_cast<GLsizei>(instanceCount), baseVertex, firstInstance);
        checkGlError("drawIndexed");
    }

    void drawIndexedIndirect(const IBuffer* indirectBuffer, std::size_t byteOffset,
                             std::uint32_t drawCount, std::uint32_t stride) override
    {
        if (indirectBuffer == nullptr || drawCount == 0) {
            return;
        }
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, indirectBuffer->nativeHandle());
        // NOLINTNEXTLINE(performance-no-int-to-ptr)
        const void* offsetPtr = reinterpret_cast<const void*>(byteOffset);
        glMultiDrawElementsIndirect(
            m_topology, m_indexType, offsetPtr, static_cast<GLsizei>(drawCount),
            static_cast<GLsizei>(stride == 0 ? sizeof(DrawIndexedIndirectCommand) : stride));
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
        checkGlError("drawIndexedIndirect");
    }

    void drawIndexedIndirectCount(const IBuffer* indirectBuffer, std::size_t byteOffset,
                                  const IBuffer* countBuffer, std::size_t countByteOffset,
                                  std::uint32_t maxDrawCount, std::uint32_t stride) override
    {
        if (indirectBuffer == nullptr || countBuffer == nullptr || maxDrawCount == 0) {
            return;
        }
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, indirectBuffer->nativeHandle());
        glBindBuffer(GL_PARAMETER_BUFFER, countBuffer->nativeHandle());
        // NOLINTNEXTLINE(performance-no-int-to-ptr)
        const void* offsetPtr = reinterpret_cast<const void*>(byteOffset);
        glMultiDrawElementsIndirectCount(
            m_topology, m_indexType, offsetPtr, static_cast<GLintptr>(countByteOffset),
            static_cast<GLsizei>(maxDrawCount),
            static_cast<GLsizei>(stride == 0 ? sizeof(DrawIndexedIndirectCommand) : stride));
        glBindBuffer(GL_PARAMETER_BUFFER, 0);
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
        checkGlError("drawIndexedIndirectCount");
    }

    void dispatchCompute(std::uint32_t groupsX, std::uint32_t groupsY,
                         std::uint32_t groupsZ) override
    {
        if (groupsX == 0 || groupsY == 0 || groupsZ == 0) {
            return;
        }
        glDispatchCompute(groupsX, groupsY, groupsZ);
        checkGlError("dispatchCompute");
    }

    void memoryBarrier(MemoryBarrierFlags flags) override
    {
        GLbitfield bits = 0;
        const auto raw = static_cast<std::uint8_t>(flags);
        if ((raw & static_cast<std::uint8_t>(MemoryBarrierFlags::ShaderStorage)) != 0) {
            bits |= static_cast<GLbitfield>(GL_SHADER_STORAGE_BARRIER_BIT);
        }
        if ((raw & static_cast<std::uint8_t>(MemoryBarrierFlags::ShaderImageAccess)) != 0) {
            bits |= static_cast<GLbitfield>(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
        }
        if ((raw & static_cast<std::uint8_t>(MemoryBarrierFlags::TextureFetch)) != 0) {
            bits |= static_cast<GLbitfield>(GL_TEXTURE_FETCH_BARRIER_BIT);
        }
        if ((raw & static_cast<std::uint8_t>(MemoryBarrierFlags::Uniform)) != 0) {
            bits |= static_cast<GLbitfield>(GL_UNIFORM_BARRIER_BIT);
        }
        if ((raw & static_cast<std::uint8_t>(MemoryBarrierFlags::BufferUpdate)) != 0) {
            bits |= static_cast<GLbitfield>(GL_BUFFER_UPDATE_BARRIER_BIT);
        }
        if ((raw & static_cast<std::uint8_t>(MemoryBarrierFlags::Framebuffer)) != 0) {
            bits |= static_cast<GLbitfield>(GL_FRAMEBUFFER_BARRIER_BIT);
        }
        if ((raw & static_cast<std::uint8_t>(MemoryBarrierFlags::Command)) != 0) {
            bits |= static_cast<GLbitfield>(GL_COMMAND_BARRIER_BIT);
        }
        if (flags == MemoryBarrierFlags::All) {
            bits = static_cast<GLbitfield>(GL_ALL_BARRIER_BITS);
        }
        if (bits != 0) {
            glMemoryBarrier(bits);
        }
    }

    void blitFramebuffer(const IFramebuffer* src, const IFramebuffer* dst, std::uint32_t srcW,
                         std::uint32_t srcH, std::uint32_t dstW, std::uint32_t dstH, bool blitColor,
                         bool blitDepth, FilterMode filter) override
    {
        const GLuint srcId = src != nullptr ? src->nativeHandle() : 0u;
        const GLuint dstId = dst != nullptr ? dst->nativeHandle() : 0u;
        GLbitfield mask = 0;
        if (blitColor) {
            mask |= static_cast<GLbitfield>(GL_COLOR_BUFFER_BIT);
        }
        if (blitDepth) {
            mask |= static_cast<GLbitfield>(GL_DEPTH_BUFFER_BIT);
        }
        const GLenum glFilter =
            (filter == FilterMode::Linear && !blitDepth) ? GL_LINEAR : GL_NEAREST;
        glBlitNamedFramebuffer(srcId, dstId, 0, 0, static_cast<GLint>(srcW),
                               static_cast<GLint>(srcH), 0, 0, static_cast<GLint>(dstW),
                               static_cast<GLint>(dstH), mask, glFilter);
        checkGlError("blitFramebuffer");
    }

    void pushDebugGroup(std::string_view label) override
    {
        if (m_debugGroups && glPushDebugGroup != nullptr && !label.empty()) {
            glPushDebugGroup(GL_DEBUG_SOURCE_APPLICATION, 0, static_cast<GLsizei>(label.size()),
                             label.data());
        }
    }

    void popDebugGroup() override
    {
        if (m_debugGroups && glPopDebugGroup != nullptr) {
            glPopDebugGroup();
        }
    }

    void checkGlError(const char* site)
    {
        if (m_errorChecking == nullptr || !(*m_errorChecking)) {
            return;
        }
        for (;;) {
            const GLenum err = glGetError();
            if (err == GL_NO_ERROR) {
                break;
            }
            g_glDebugErrorCount.fetch_add(1, std::memory_order_relaxed);
            GE_LOG_ERROR("GL46 error 0x" << std::hex << err << std::dec << " after " << site);
        }
    }

private:
    void setSrgbFramebuffer(bool enable)
    {
        if (m_initialized && m_srgbFramebuffer == enable) {
            ++m_stats->stateCacheHits;
            return;
        }
        if (enable) {
            glEnable(GL_FRAMEBUFFER_SRGB);
        } else {
            glDisable(GL_FRAMEBUFFER_SRGB);
        }
        m_srgbFramebuffer = enable;
        ++m_stats->stateChanges;
    }

    void setDepthWrite(bool enable)
    {
        if (m_initialized && m_depthStencil.depthWriteEnable == enable) {
            ++m_stats->stateCacheHits;
            return;
        }
        glDepthMask(enable ? GL_TRUE : GL_FALSE);
        m_depthStencil.depthWriteEnable = enable;
        ++m_stats->stateChanges;
    }

    void setColorWriteMask(bool r, bool g, bool b, bool a)
    {
        if (m_initialized && m_blend.colorWriteR == r && m_blend.colorWriteG == g &&
            m_blend.colorWriteB == b && m_blend.colorWriteA == a) {
            ++m_stats->stateCacheHits;
            return;
        }
        glColorMask(r ? GL_TRUE : GL_FALSE, g ? GL_TRUE : GL_FALSE, b ? GL_TRUE : GL_FALSE,
                    a ? GL_TRUE : GL_FALSE);
        m_blend.colorWriteR = r;
        m_blend.colorWriteG = g;
        m_blend.colorWriteB = b;
        m_blend.colorWriteA = a;
        ++m_stats->stateChanges;
    }

    void applyRasterState(const RasterState& r)
    {
        if (!m_initialized || m_raster.cullMode != r.cullMode) {
            if (r.cullMode == CullMode::None) {
                glDisable(GL_CULL_FACE);
            } else {
                glEnable(GL_CULL_FACE);
                glCullFace(r.cullMode == CullMode::Front ? GL_FRONT : GL_BACK);
            }
            m_raster.cullMode = r.cullMode;
            ++m_stats->stateChanges;
        } else {
            ++m_stats->stateCacheHits;
        }

        if (!m_initialized || m_raster.frontFace != r.frontFace) {
            glFrontFace(r.frontFace == FrontFace::Clockwise ? GL_CW : GL_CCW);
            m_raster.frontFace = r.frontFace;
            ++m_stats->stateChanges;
        } else {
            ++m_stats->stateCacheHits;
        }

        if (!m_initialized || m_raster.wireframe != r.wireframe) {
            glPolygonMode(GL_FRONT_AND_BACK, r.wireframe ? GL_LINE : GL_FILL);
            m_raster.wireframe = r.wireframe;
            ++m_stats->stateChanges;
        }

        if (!m_initialized || m_raster.depthClampEnable != r.depthClampEnable) {
            if (r.depthClampEnable) {
                glEnable(GL_DEPTH_CLAMP);
            } else {
                glDisable(GL_DEPTH_CLAMP);
            }
            m_raster.depthClampEnable = r.depthClampEnable;
            ++m_stats->stateChanges;
        }

        if (!m_initialized || m_scissorEnabled != r.scissorEnable) {
            if (r.scissorEnable) {
                glEnable(GL_SCISSOR_TEST);
            } else {
                glDisable(GL_SCISSOR_TEST);
            }
            m_scissorEnabled = r.scissorEnable;
            ++m_stats->stateChanges;
        }

        if (!m_initialized || m_raster.depthBiasEnable != r.depthBiasEnable ||
            m_raster.depthBiasConstantFactor != r.depthBiasConstantFactor ||
            m_raster.depthBiasSlopeFactor != r.depthBiasSlopeFactor) {
            if (r.depthBiasEnable) {
                glEnable(GL_POLYGON_OFFSET_FILL);
                glPolygonOffset(r.depthBiasSlopeFactor, r.depthBiasConstantFactor);
            } else {
                glDisable(GL_POLYGON_OFFSET_FILL);
            }
            m_raster.depthBiasEnable = r.depthBiasEnable;
            m_raster.depthBiasConstantFactor = r.depthBiasConstantFactor;
            m_raster.depthBiasSlopeFactor = r.depthBiasSlopeFactor;
            ++m_stats->stateChanges;
        }

        if (!m_initialized || m_raster.lineWidth != r.lineWidth) {
            glLineWidth(std::max(1.0f, r.lineWidth));
            m_raster.lineWidth = r.lineWidth;
        }
    }

    void applyDepthState(const DepthStencilState& d)
    {
        if (!m_initialized || m_depthStencil.depthTestEnable != d.depthTestEnable) {
            if (d.depthTestEnable) {
                glEnable(GL_DEPTH_TEST);
            } else {
                glDisable(GL_DEPTH_TEST);
            }
            m_depthStencil.depthTestEnable = d.depthTestEnable;
            ++m_stats->stateChanges;
        } else {
            ++m_stats->stateCacheHits;
        }

        setDepthWrite(d.depthWriteEnable);

        if (!m_initialized || m_depthStencil.depthCompareOp != d.depthCompareOp) {
            glDepthFunc(mapCompareOp(d.depthCompareOp));
            m_depthStencil.depthCompareOp = d.depthCompareOp;
            ++m_stats->stateChanges;
        } else {
            ++m_stats->stateCacheHits;
        }
    }

    void applyBlendState(const BlendState& b)
    {
        if (!m_initialized || m_blend.blendEnable != b.blendEnable) {
            if (b.blendEnable) {
                glEnable(GL_BLEND);
            } else {
                glDisable(GL_BLEND);
            }
            m_blend.blendEnable = b.blendEnable;
            ++m_stats->stateChanges;
        } else {
            ++m_stats->stateCacheHits;
        }

        // The factors are written whenever the cache is not initialized, even
        // with blending off: GL's default function is ONE/ZERO while the cache
        // starts from BlendState{}, so skipping them here let a later standard
        // alpha pipeline match a cached function GL never had (M6 replay HUD).
        if (!m_initialized || (b.blendEnable && (m_blend.srcColorFactor != b.srcColorFactor ||
                                                 m_blend.dstColorFactor != b.dstColorFactor ||
                                                 m_blend.srcAlphaFactor != b.srcAlphaFactor ||
                                                 m_blend.dstAlphaFactor != b.dstAlphaFactor ||
                                                 m_blend.colorBlendOp != b.colorBlendOp ||
                                                 m_blend.alphaBlendOp != b.alphaBlendOp))) {
            glBlendFuncSeparate(mapBlendFactor(b.srcColorFactor), mapBlendFactor(b.dstColorFactor),
                                mapBlendFactor(b.srcAlphaFactor), mapBlendFactor(b.dstAlphaFactor));
            glBlendEquationSeparate(mapBlendOp(b.colorBlendOp), mapBlendOp(b.alphaBlendOp));
            m_blend.srcColorFactor = b.srcColorFactor;
            m_blend.dstColorFactor = b.dstColorFactor;
            m_blend.srcAlphaFactor = b.srcAlphaFactor;
            m_blend.dstAlphaFactor = b.dstAlphaFactor;
            m_blend.colorBlendOp = b.colorBlendOp;
            m_blend.alphaBlendOp = b.alphaBlendOp;
            ++m_stats->stateChanges;
        }

        setColorWriteMask(b.colorWriteR, b.colorWriteG, b.colorWriteB, b.colorWriteA);
    }

    StateCacheStats* m_stats = nullptr;
    const bool* m_errorChecking = nullptr;
    bool m_debugGroups = false;

    bool m_initialized = false;
    std::uint64_t m_boundFboUid = 0xFFFFFFFFFFFFFFFFull;
    std::uint64_t m_boundPipelineUid = 0xFFFFFFFFFFFFFFFFull;
    std::uint64_t m_boundProgramUid = 0xFFFFFFFFFFFFFFFFull;
    GLuint m_boundProgramHandle = 0xFFFFFFFFu;
    std::uint64_t m_boundVaoUid = 0xFFFFFFFFFFFFFFFFull;
    std::uint64_t m_boundVbVaoUid = 0;
    std::uint64_t m_boundVbUid = 0;
    std::size_t m_boundVbOffset = 0;
    std::uint32_t m_boundVbStride = 0;
    std::uint64_t m_boundIbVaoUid = 0;
    std::uint64_t m_boundIbUid = 0;
    const Gl46Pipeline* m_currentPipeline = nullptr;
    GLenum m_indexType = GL_UNSIGNED_INT;
    GLenum m_topology = GL_TRIANGLES;
    Viewport m_viewport{};
    RasterState m_raster{};
    DepthStencilState m_depthStencil{};
    BlendState m_blend{};
    bool m_srgbFramebuffer = false;
    bool m_scissorEnabled = false;

    std::array<BoundBufferRange, 16> m_ubos{};
    std::array<BoundBufferRange, 16> m_ssbos{};
    std::array<BoundTextureUnit, 32> m_texUnits{};
};

// ---------------------------------------------------------------------------
// Gl46Device
// ---------------------------------------------------------------------------
class Gl46Device final : public IDevice
{
public:
    Gl46Device(ProcAddressFn getProc, const DeviceConfig& config)
        : m_errorChecking(config.enableErrorChecking)
    {
        if (getProc == nullptr) {
            throw std::runtime_error("Gl46Device: null proc resolver");
        }
        if (gladLoadGLLoader(reinterpret_cast<GLADloadproc>(getProc)) == 0) {
            throw std::runtime_error("Gl46Device: glad failed to load OpenGL entry points");
        }

        GLint major = 0;
        GLint minor = 0;
        glGetIntegerv(GL_MAJOR_VERSION, &major);
        glGetIntegerv(GL_MINOR_VERSION, &minor);
        if (major < 4 || (major == 4 && minor < 6)) {
            throw std::runtime_error("Gl46Device: OpenGL 4.6 Core is required (got " +
                                     std::to_string(major) + "." + std::to_string(minor) + ")");
        }

        const char* vendor = reinterpret_cast<const char*>(glGetString(GL_VENDOR));
        const char* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
        const char* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));

        m_caps.backend = BackendType::OpenGL46;
        m_caps.vendor = vendor != nullptr ? vendor : "unknown";
        m_caps.renderer = renderer != nullptr ? renderer : "unknown";
        m_caps.version = version != nullptr ? version : "4.6";
        m_caps.majorVersion = major;
        m_caps.minorVersion = minor;
        m_caps.supportsPersistentMapping = true;
        m_caps.supportsCompute = true;
        m_caps.supportsBC7 =
            (GLAD_GL_ARB_texture_compression_bptc != 0) || (major >= 4 && minor >= 2);
        m_caps.supportsBC5 = (GLAD_GL_ARB_texture_compression_rgtc != 0) || (major >= 3);
        m_caps.supportsDebugOutput =
            (GLAD_GL_KHR_debug != 0) || (glDebugMessageCallback != nullptr);

        GLint maxSamples = 1;
        glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
        m_caps.maxSamples = static_cast<std::uint32_t>(std::max(1, maxSamples));

        if (GLAD_GL_EXT_texture_filter_anisotropic != 0 || major >= 4) {
            GLfloat maxAniso = 1.0f;
            glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY, &maxAniso);
            m_caps.maxAnisotropy = std::max(1.0f, maxAniso);
        }

        glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);

        if (config.enableDebugCallback && m_caps.supportsDebugOutput &&
            glDebugMessageCallback != nullptr) {
            glEnable(GL_DEBUG_OUTPUT);
            if (config.enableErrorChecking) {
                glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
            }
            glDebugMessageCallback(glDebugCallback, nullptr);
            glDebugMessageControl(GL_DONT_CARE, GL_DONT_CARE, GL_DEBUG_SEVERITY_NOTIFICATION, 0,
                                  nullptr, GL_FALSE);
        }

        // Drain any benign context-creation error bit before the renderer runs.
        while (glGetError() != GL_NO_ERROR) {
        }

        m_cmd = std::make_unique<Gl46CommandList>(&m_cacheStats, &m_errorChecking,
                                                  m_caps.supportsDebugOutput);

        GE_LOG_INFO("RHI initialized: OpenGL "
                    << m_caps.version << " [" << m_caps.renderer << "] (BC7=" << m_caps.supportsBC7
                    << ", BC5=" << m_caps.supportsBC5 << ", maxSamples=" << m_caps.maxSamples
                    << ")");
    }

    ~Gl46Device() override
    {
        if (m_caps.supportsDebugOutput && glDebugMessageCallback != nullptr) {
            glDebugMessageCallback(nullptr, nullptr);
        }
    }

    Gl46Device(const Gl46Device&) = delete;
    Gl46Device& operator=(const Gl46Device&) = delete;
    Gl46Device(Gl46Device&&) = delete;
    Gl46Device& operator=(Gl46Device&&) = delete;

    BackendType backend() const noexcept override
    {
        return BackendType::OpenGL46;
    }
    const DeviceCapabilities& capabilities() const noexcept override
    {
        return m_caps;
    }

    std::shared_ptr<IBuffer> createBuffer(const BufferDesc& desc, const void* initialData) override
    {
        auto buf = std::make_shared<Gl46Buffer>(desc, initialData, m_caps.supportsDebugOutput);
        m_cmd->checkGlError("createBuffer");
        return buf;
    }

    std::shared_ptr<ITexture> createTexture(const TextureDesc& desc, const void* initialData,
                                            std::size_t initialByteSize) override
    {
        auto tex = std::make_shared<Gl46Texture>(desc, initialData, initialByteSize,
                                                 m_caps.supportsDebugOutput);
        m_cmd->checkGlError("createTexture");
        return tex;
    }

    std::shared_ptr<ISampler> createSampler(const SamplerDesc& desc) override
    {
        auto samp =
            std::make_shared<Gl46Sampler>(desc, m_caps.maxAnisotropy, m_caps.supportsDebugOutput);
        m_cmd->checkGlError("createSampler");
        return samp;
    }

    std::shared_ptr<IShaderProgram> createShaderProgram(const ShaderProgramDesc& desc) override
    {
        auto prog = std::make_shared<Gl46ShaderProgram>(desc, m_caps.supportsDebugOutput);
        m_cmd->checkGlError("createShaderProgram");
        return prog;
    }

    std::shared_ptr<IPipeline> createGraphicsPipeline(const GraphicsPipelineDesc& desc) override
    {
        auto pipe = std::make_shared<Gl46Pipeline>(desc, m_caps.supportsDebugOutput);
        m_cmd->checkGlError("createGraphicsPipeline");
        return pipe;
    }

    std::shared_ptr<IPipeline> createComputePipeline(const ComputePipelineDesc& desc) override
    {
        return std::make_shared<Gl46Pipeline>(desc);
    }

    std::shared_ptr<IFramebuffer> createFramebuffer(const FramebufferDesc& desc) override
    {
        auto fbo = std::make_shared<Gl46Framebuffer>(desc, m_caps.supportsDebugOutput);
        m_cmd->checkGlError("createFramebuffer");
        return fbo;
    }

    std::shared_ptr<ITimerQuery> createTimerQuery(const std::string& debugName) override
    {
        return std::make_shared<Gl46TimerQuery>(debugName, m_caps.supportsDebugOutput);
    }

    ICommandList& immediateCommandList() override
    {
        return *m_cmd;
    }

    std::vector<std::uint8_t> readDefaultFramebufferRGBA8(std::uint32_t width,
                                                          std::uint32_t height) const override
    {
        std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * height * 4u);
        GLint prevReadFbo = 0;
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevReadFbo);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        glReadBuffer(GL_BACK);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height), GL_RGBA,
                     GL_UNSIGNED_BYTE, pixels.data());
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevReadFbo));
        return pixels;
    }

    void finish() override
    {
        glFinish();
    }

    StateCacheStats stateCacheStats() const noexcept override
    {
        return m_cacheStats;
    }
    void resetStateCacheStats() noexcept override
    {
        m_cacheStats = {};
    }
    void invalidateStateCache() noexcept override
    {
        m_cmd->invalidate();
    }

    void setErrorChecking(bool enabled) noexcept override
    {
        m_errorChecking = enabled;
    }
    bool errorCheckingEnabled() const noexcept override
    {
        return m_errorChecking;
    }
    std::uint64_t debugErrorCount() const noexcept override
    {
        return g_glDebugErrorCount.load(std::memory_order_relaxed);
    }
    void resetDebugErrorCount() noexcept override
    {
        g_glDebugErrorCount.store(0, std::memory_order_relaxed);
    }

    void injectInvalidApiCallForTesting() override
    {
        // Deliberately pass an invalid bitmask to glClear so both KHR_debug and
        // glGetError paths report it deterministically.
        glClear(0x00000001u);
        m_cmd->checkGlError("injectInvalidApiCallForTesting");
    }

private:
    DeviceCapabilities m_caps{};
    StateCacheStats m_cacheStats{};
    bool m_errorChecking = false;
    std::unique_ptr<Gl46CommandList> m_cmd;
};

} // namespace

std::unique_ptr<IDevice> createGl46Device(ProcAddressFn getProc, const DeviceConfig& config)
{
    return std::make_unique<Gl46Device>(getProc, config);
}

} // namespace ge::rhi
