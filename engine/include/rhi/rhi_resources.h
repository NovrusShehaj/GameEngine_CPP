// engine/include/rhi/rhi_resources.h
// Move-only/RAII RHI resource interfaces (M3-01, D-03).
//
// Replaces the legacy M1 GL wrappers (Shader, Texture2D, VertexBuffer,
// IndexBuffer, VertexArray) with backend-agnostic resources backed by OpenGL 4.6
// DSA immutable storage in rhi/gl46 or in-memory state in MockDevice.
#pragma once

#include "rhi/rhi_types.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ge::rhi
{

class RhiResource
{
public:
    virtual ~RhiResource() = default;

    RhiResource(const RhiResource&) = delete;
    RhiResource& operator=(const RhiResource&) = delete;
    RhiResource(RhiResource&&) = delete;
    RhiResource& operator=(RhiResource&&) = delete;

    virtual std::uint32_t nativeHandle() const noexcept = 0;
    virtual const std::string& debugName() const noexcept = 0;

    // Monotonic 64-bit UID that never recycles when driver GLuint handles are reused.
    std::uint64_t resourceUid() const noexcept
    {
        return m_uid;
    }

protected:
    RhiResource() noexcept : m_uid(s_nextUid.fetch_add(1, std::memory_order_relaxed)) {}

private:
    static inline std::atomic<std::uint64_t> s_nextUid{1};
    std::uint64_t m_uid = 0;
};

class IBuffer : public RhiResource
{
public:
    virtual const BufferDesc& desc() const noexcept = 0;
    std::size_t size() const noexcept
    {
        return desc().size;
    }

    // Non-null when created with MemoryAccess::CpuToGpuPersistent.
    virtual void* mappedPtr() noexcept = 0;
    virtual const void* mappedPtr() const noexcept = 0;

    // Uploads bytes via DSA (glNamedBufferSubData or memcpy for persistent).
    virtual void upload(std::size_t offset, std::size_t byteSize, const void* data) = 0;
    // Reads bytes back to CPU (used for verification/readback buffers).
    virtual void download(std::size_t offset, std::size_t byteSize, void* outData) const = 0;
};

class ITexture : public RhiResource
{
public:
    static constexpr std::uint32_t kMaxDimension = 8192;

    virtual const TextureDesc& desc() const noexcept = 0;
    std::uint32_t width() const noexcept
    {
        return desc().width;
    }
    std::uint32_t height() const noexcept
    {
        return desc().height;
    }
    TextureFormat format() const noexcept
    {
        return desc().format;
    }

    // Uploads uncompressed pixel data to a 2D texture or array/cubemap layer.
    virtual void uploadMip(std::uint32_t mipLevel, std::uint32_t arrayLayer, const void* data,
                           std::size_t byteSize) = 0;

    // Uploads compressed (BC7/BC5) block data to a specific mip level.
    virtual void uploadCompressedMip(std::uint32_t mipLevel, std::uint32_t arrayLayer,
                                     const void* data, std::size_t byteSize) = 0;

    // Generates mip chain from mip 0 on the GPU via DSA (glGenerateTextureMipmap).
    virtual void generateMipmaps() = 0;
};

class ISampler : public RhiResource
{
public:
    virtual const SamplerDesc& desc() const noexcept = 0;
};

class IShaderProgram : public RhiResource
{
public:
    virtual bool isCompute() const noexcept = 0;
    virtual const ShaderReflection& reflection() const noexcept = 0;
};

struct GraphicsPipelineDesc {
    std::shared_ptr<IShaderProgram> shader;
    VertexLayoutDesc vertexLayout;
    PrimitiveTopology topology = PrimitiveTopology::Triangles;
    RasterState raster;
    DepthStencilState depthStencil;
    BlendState blend;
    bool framebufferSrgb = false;
    std::string debugName;
};

struct ComputePipelineDesc {
    std::shared_ptr<IShaderProgram> shader;
    std::string debugName;
};

class IPipeline : public RhiResource
{
public:
    virtual bool isCompute() const noexcept = 0;
    virtual const GraphicsPipelineDesc& graphicsDesc() const noexcept = 0;
    virtual const ComputePipelineDesc& computeDesc() const noexcept = 0;
    virtual IShaderProgram* shader() const noexcept = 0;
};

struct FramebufferAttachment {
    std::shared_ptr<ITexture> texture;
    std::uint32_t mipLevel = 0;
    std::uint32_t layer = 0;
    bool attachSingleLayer = false; // true to attach one array/cubemap layer to 2D target
};

struct FramebufferDesc {
    std::vector<FramebufferAttachment> colorAttachments;
    FramebufferAttachment depthAttachment;
    bool hasDepth = false;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::string debugName;
};

class IFramebuffer : public RhiResource
{
public:
    virtual const FramebufferDesc& desc() const noexcept = 0;
    virtual bool complete() const noexcept = 0;
    std::uint32_t width() const noexcept
    {
        return desc().width;
    }
    std::uint32_t height() const noexcept
    {
        return desc().height;
    }

    // Reads RGBA8 pixels from color attachment `attachmentIndex` (for golden
    // tests and screenshot capture).
    virtual std::vector<std::uint8_t> readPixelsRGBA8(std::uint32_t attachmentIndex = 0) const = 0;

    // Reads RGBA32F pixels from float HDR attachments for precision tests.
    virtual std::vector<float> readPixelsRGBA32F(std::uint32_t attachmentIndex = 0) const = 0;
};

class ITimerQuery : public RhiResource
{
public:
    virtual void begin() = 0;
    virtual void end() = 0;
    // Non-blocking query of the latest completed GPU duration in milliseconds.
    virtual double elapsedMilliseconds() const = 0;
};

// Move-only value handle wrapping an owning resource pointer, preserving the
// move-transfer and zero-after-move invariants verified by ownership_tests.
template <typename InterfaceT>
class UniqueHandle
{
public:
    UniqueHandle() = default;
    explicit UniqueHandle(std::shared_ptr<InterfaceT> ptr) noexcept : m_ptr(std::move(ptr)) {}

    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    UniqueHandle(UniqueHandle&& other) noexcept : m_ptr(std::move(other.m_ptr)) {}
    UniqueHandle& operator=(UniqueHandle&& other) noexcept
    {
        if (this != &other) {
            m_ptr = std::move(other.m_ptr);
        }
        return *this;
    }

    ~UniqueHandle() = default;

    bool valid() const noexcept
    {
        return m_ptr != nullptr && m_ptr->nativeHandle() != 0;
    }

    std::uint32_t handle() const noexcept
    {
        return m_ptr ? m_ptr->nativeHandle() : 0u;
    }

    InterfaceT* get() const noexcept
    {
        return m_ptr.get();
    }

    const std::shared_ptr<InterfaceT>& shared() const noexcept
    {
        return m_ptr;
    }

    InterfaceT* operator->() const noexcept
    {
        return m_ptr.get();
    }

    InterfaceT& operator*() const noexcept
    {
        return *m_ptr;
    }

    void reset() noexcept
    {
        m_ptr.reset();
    }

private:
    std::shared_ptr<InterfaceT> m_ptr;
};

using BufferHandle = UniqueHandle<IBuffer>;
using TextureHandle = UniqueHandle<ITexture>;
using SamplerHandle = UniqueHandle<ISampler>;
using ShaderHandle = UniqueHandle<IShaderProgram>;
using PipelineHandle = UniqueHandle<IPipeline>;
using FramebufferHandle = UniqueHandle<IFramebuffer>;
using TimerQueryHandle = UniqueHandle<ITimerQuery>;

} // namespace ge::rhi
