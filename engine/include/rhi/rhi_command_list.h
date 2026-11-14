// engine/include/rhi/rhi_command_list.h
// Command recording / submission interface for ge::rhi (M3-01, D-03).
#pragma once

#include "rhi/rhi_resources.h"

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ge::rhi
{

struct RenderPassClearDesc {
    IFramebuffer* framebuffer = nullptr; // nullptr = default window backbuffer
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    LoadOp colorLoadOp = LoadOp::Clear;
    glm::vec4 clearColor{0.0f, 0.0f, 0.0f, 1.0f};
    LoadOp depthLoadOp = LoadOp::Clear;
    float clearDepth = 1.0f;
    bool srgbFramebuffer = false;
};

class ICommandList
{
public:
    ICommandList() = default;
    virtual ~ICommandList() = default;
    ICommandList(const ICommandList&) = delete;
    ICommandList& operator=(const ICommandList&) = delete;
    ICommandList(ICommandList&&) = delete;
    ICommandList& operator=(ICommandList&&) = delete;
    // Render pass lifecycle
    virtual void beginRenderPass(const RenderPassClearDesc& desc) = 0;
    virtual void endRenderPass() = 0;

    // Viewport & Scissor
    virtual void setViewport(const Viewport& viewport) = 0;
    virtual void setScissor(const ScissorRect& rect) = 0;

    // Pipeline binding (redundant binds skipped by state cache)
    virtual void bindPipeline(const IPipeline* pipeline) = 0;

    // Geometry binding
    virtual void bindVertexBuffer(std::uint32_t binding, const IBuffer* buffer,
                                  std::size_t offset = 0, std::uint32_t stride = 0) = 0;
    virtual void bindIndexBuffer(const IBuffer* buffer,
                                 IndexType indexType = IndexType::UInt32) = 0;

    // Descriptor / resource binding
    virtual void bindUniformBuffer(std::uint32_t slot, const IBuffer* buffer,
                                   std::size_t offset = 0, std::size_t range = 0) = 0;
    virtual void bindStorageBuffer(std::uint32_t slot, const IBuffer* buffer,
                                   std::size_t offset = 0, std::size_t range = 0) = 0;
    virtual void bindTexture(std::uint32_t unit, const ITexture* texture,
                             const ISampler* sampler = nullptr) = 0;
    virtual void bindImageTexture(std::uint32_t unit, const ITexture* texture,
                                  std::uint32_t mipLevel, bool layered, std::uint32_t layer,
                                  ImageAccess access, TextureFormat format) = 0;

    // Push/cached-location uniforms (uses integer location from ShaderReflection;
    // location < 0 is a deterministic no-op).
    virtual void setUniformInt(std::int32_t location, std::int32_t value) = 0;
    virtual void setUniformFloat(std::int32_t location, float value) = 0;
    virtual void setUniformVec2(std::int32_t location, const glm::vec2& value) = 0;
    virtual void setUniformVec3(std::int32_t location, const glm::vec3& value) = 0;
    virtual void setUniformVec4(std::int32_t location, const glm::vec4& value) = 0;
    virtual void setUniformMat4(std::int32_t location, const glm::mat4& value) = 0;

    // Draw & Compute commands
    virtual void draw(std::uint32_t vertexCount, std::uint32_t instanceCount = 1,
                      std::uint32_t firstVertex = 0, std::uint32_t firstInstance = 0) = 0;
    virtual void drawIndexed(std::uint32_t indexCount, std::uint32_t instanceCount = 1,
                             std::size_t indexByteOffset = 0, std::int32_t baseVertex = 0,
                             std::uint32_t firstInstance = 0) = 0;

    // M7-05 multi-draw indirect. `stride` is 0 for tightly packed
    // DrawIndexedIndirectCommand records. The buffers must outlive the command
    // list submission; the caller owns synchronization.
    virtual void drawIndexedIndirect(const IBuffer* indirectBuffer, std::size_t byteOffset,
                                     std::uint32_t drawCount, std::uint32_t stride = 0) = 0;
    // GL 4.6 multi-draw indirect count: the draw count is read from
    // `countBuffer`, enabling a compute pass to compact it on the GPU.
    virtual void drawIndexedIndirectCount(const IBuffer* indirectBuffer, std::size_t byteOffset,
                                          const IBuffer* countBuffer, std::size_t countByteOffset,
                                          std::uint32_t maxDrawCount, std::uint32_t stride = 0) = 0;

    virtual void dispatchCompute(std::uint32_t groupsX, std::uint32_t groupsY,
                                 std::uint32_t groupsZ) = 0;
    virtual void memoryBarrier(MemoryBarrierFlags flags) = 0;

    // Framebuffer blit / MSAA resolve
    virtual void blitFramebuffer(const IFramebuffer* src, const IFramebuffer* dst,
                                 std::uint32_t srcW, std::uint32_t srcH, std::uint32_t dstW,
                                 std::uint32_t dstH, bool blitColor = true, bool blitDepth = false,
                                 FilterMode filter = FilterMode::Nearest) = 0;

    // RenderDoc / KHR_debug pass markers (M3-01, M3-09)
    virtual void pushDebugGroup(std::string_view label) = 0;
    virtual void popDebugGroup() = 0;
};

// Scoped RAII helper for RenderDoc debug groups.
class ScopedDebugGroup
{
public:
    ScopedDebugGroup(ICommandList& cmd, std::string_view label) : m_cmd(cmd)
    {
        m_cmd.pushDebugGroup(label);
    }
    ~ScopedDebugGroup()
    {
        m_cmd.popDebugGroup();
    }
    ScopedDebugGroup(const ScopedDebugGroup&) = delete;
    ScopedDebugGroup& operator=(const ScopedDebugGroup&) = delete;
    ScopedDebugGroup(ScopedDebugGroup&&) = delete;
    ScopedDebugGroup& operator=(ScopedDebugGroup&&) = delete;

private:
    ICommandList& m_cmd;
};

} // namespace ge::rhi
