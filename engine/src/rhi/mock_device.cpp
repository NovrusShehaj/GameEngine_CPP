// engine/src/rhi/mock_device.cpp
// Deterministic CPU-only RHI backend for unit and headless-compatible tests (M3-01).
//
// Invariant: zero OpenGL headers or symbols. Simulates immutable buffers,
// persistent mapped memory, mipmapped/compressed textures, shader reflection,
// state caching, timer queries, and command recording entirely in memory.
#include "rhi/rhi_device.h"

#include "core/log.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <regex>
#include <stdexcept>
#include <utility>

namespace ge::rhi
{

namespace
{

class MockBuffer final : public IBuffer
{
public:
    MockBuffer(std::uint32_t id, BufferDesc desc, const void* initialData, MockDeviceState* state)
        : m_id(id), m_desc(std::move(desc)), m_data(m_desc.size, 0u), m_state(state)
    {
        if (m_desc.size == 0) {
            throw std::runtime_error("MockBuffer: zero-size buffer is invalid");
        }
        if (initialData != nullptr) {
            std::memcpy(m_data.data(), initialData, m_desc.size);
        }
        if (m_state != nullptr) {
            ++m_state->liveBuffers;
        }
    }

    ~MockBuffer() override
    {
        if (m_state != nullptr && m_state->liveBuffers > 0) {
            --m_state->liveBuffers;
        }
    }

    MockBuffer(const MockBuffer&) = delete;
    MockBuffer& operator=(const MockBuffer&) = delete;
    MockBuffer(MockBuffer&&) = delete;
    MockBuffer& operator=(MockBuffer&&) = delete;

    std::uint32_t nativeHandle() const noexcept override
    {
        return m_id;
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
        return m_desc.memoryAccess == MemoryAccess::CpuToGpuPersistent ? m_data.data() : nullptr;
    }
    const void* mappedPtr() const noexcept override
    {
        return m_desc.memoryAccess == MemoryAccess::CpuToGpuPersistent ? m_data.data() : nullptr;
    }

    void upload(std::size_t offset, std::size_t byteSize, const void* data) override
    {
        if (byteSize == 0 || data == nullptr) {
            return;
        }
        if (offset + byteSize > m_data.size()) {
            throw std::runtime_error("MockBuffer::upload: range exceeds immutable buffer size");
        }
        std::memcpy(m_data.data() + offset, data, byteSize);
    }

    void download(std::size_t offset, std::size_t byteSize, void* outData) const override
    {
        if (byteSize == 0 || outData == nullptr) {
            return;
        }
        if (offset + byteSize > m_data.size()) {
            throw std::runtime_error("MockBuffer::download: range exceeds buffer size");
        }
        std::memcpy(outData, m_data.data() + offset, byteSize);
    }

private:
    std::uint32_t m_id = 0;
    BufferDesc m_desc;
    std::vector<std::uint8_t> m_data;
    MockDeviceState* m_state = nullptr;
};

class MockTexture final : public ITexture
{
public:
    MockTexture(std::uint32_t id, TextureDesc desc, const void* initialData,
                std::size_t initialBytes, MockDeviceState* state)
        : m_id(id), m_desc(std::move(desc)), m_state(state)
    {
        if (m_desc.width == 0 || m_desc.height == 0 || m_desc.width > kMaxDimension ||
            m_desc.height > kMaxDimension) {
            throw std::runtime_error("MockTexture: invalid texture dimensions");
        }
        const std::size_t storeBytes =
            initialBytes > 0 ? initialBytes
                             : static_cast<std::size_t>(m_desc.width) * m_desc.height * 4u;
        m_mip0.resize(storeBytes, 0u);
        if (initialData != nullptr && initialBytes <= m_mip0.size() && initialBytes > 0) {
            std::memcpy(m_mip0.data(), initialData, initialBytes);
        } else if (initialData != nullptr && initialBytes == 0) {
            std::memcpy(m_mip0.data(), initialData, m_mip0.size());
        }
        if (m_state != nullptr) {
            ++m_state->liveTextures;
        }
    }

    ~MockTexture() override
    {
        if (m_state != nullptr && m_state->liveTextures > 0) {
            --m_state->liveTextures;
        }
    }

    MockTexture(const MockTexture&) = delete;
    MockTexture& operator=(const MockTexture&) = delete;
    MockTexture(MockTexture&&) = delete;
    MockTexture& operator=(MockTexture&&) = delete;

    std::uint32_t nativeHandle() const noexcept override
    {
        return m_id;
    }
    const std::string& debugName() const noexcept override
    {
        return m_desc.debugName;
    }
    const TextureDesc& desc() const noexcept override
    {
        return m_desc;
    }

    void uploadMip(std::uint32_t mipLevel, std::uint32_t /*arrayLayer*/, const void* data,
                   std::size_t byteSize) override
    {
        if (mipLevel == 0 && data != nullptr && byteSize > 0) {
            m_mip0.assign(static_cast<const std::uint8_t*>(data),
                          static_cast<const std::uint8_t*>(data) + byteSize);
        }
    }

    void uploadCompressedMip(std::uint32_t mipLevel, std::uint32_t /*arrayLayer*/, const void* data,
                             std::size_t byteSize) override
    {
        if (mipLevel == 0 && data != nullptr && byteSize > 0) {
            m_mip0.assign(static_cast<const std::uint8_t*>(data),
                          static_cast<const std::uint8_t*>(data) + byteSize);
        }
    }

    void generateMipmaps() override
    {
        m_mipmapsGenerated = true;
    }

    const std::vector<std::uint8_t>& mip0Bytes() const noexcept
    {
        return m_mip0;
    }

private:
    std::uint32_t m_id = 0;
    TextureDesc m_desc;
    std::vector<std::uint8_t> m_mip0;
    bool m_mipmapsGenerated = false;
    MockDeviceState* m_state = nullptr;
};

class MockSampler final : public ISampler
{
public:
    MockSampler(std::uint32_t id, SamplerDesc desc, MockDeviceState* state)
        : m_id(id), m_desc(std::move(desc)), m_state(state)
    {
        if (m_state != nullptr) {
            ++m_state->liveSamplers;
        }
    }
    ~MockSampler() override
    {
        if (m_state != nullptr && m_state->liveSamplers > 0) {
            --m_state->liveSamplers;
        }
    }

    MockSampler(const MockSampler&) = delete;
    MockSampler& operator=(const MockSampler&) = delete;
    MockSampler(MockSampler&&) = delete;
    MockSampler& operator=(MockSampler&&) = delete;

    std::uint32_t nativeHandle() const noexcept override
    {
        return m_id;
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
    std::uint32_t m_id = 0;
    SamplerDesc m_desc;
    MockDeviceState* m_state = nullptr;
};

// Lightweight GLSL parser for MockDevice so ShaderSystem reflection tests work
// deterministically without a GPU driver.
ShaderReflection parseMockReflection(const ShaderProgramDesc& desc)
{
    ShaderReflection refl;
    const std::string combined = desc.vertexSource + "\n" + desc.fragmentSource + "\n" +
                                 desc.geometrySource + "\n" + desc.computeSource;

    std::int32_t nextLoc = 0;
    const std::regex uniformRe(
        R"((?:layout\s*\([^)]*\)\s*)?uniform\s+[A-Za-z0-9_]+\s+([A-Za-z_][A-Za-z0-9_]*)\s*(?:\[\s*(\d+)\s*\])?\s*;)");
    for (std::sregex_iterator it(combined.begin(), combined.end(), uniformRe), end; it != end;
         ++it) {
        const std::string name = (*it)[1].str();
        if (refl.uniforms.find(name) == refl.uniforms.end()) {
            UniformInfo info;
            info.name = name;
            info.location = nextLoc++;
            info.arraySize = (*it)[2].matched ? std::stoi((*it)[2].str()) : 1;
            refl.uniforms.emplace(name, std::move(info));
        }
    }

    std::uint32_t nextUboIdx = 0;
    const std::regex uboRe(
        R"(layout\s*\([^)]*binding\s*=\s*(\d+)[^)]*\)\s*uniform\s+([A-Za-z_][A-Za-z0-9_]*)\s*\{)");
    for (std::sregex_iterator it(combined.begin(), combined.end(), uboRe), end; it != end; ++it) {
        const std::uint32_t binding = static_cast<std::uint32_t>(std::stoul((*it)[1].str()));
        const std::string name = (*it)[2].str();
        if (refl.uniformBlocks.find(name) == refl.uniformBlocks.end()) {
            UniformBlockInfo block;
            block.name = name;
            block.blockIndex = nextUboIdx++;
            block.binding = binding;
            block.byteSize = 256;
            refl.uniformBlocks.emplace(name, std::move(block));
        }
    }

    std::uint32_t nextSsboIdx = 0;
    const std::regex ssboRe(
        R"(layout\s*\([^)]*binding\s*=\s*(\d+)[^)]*\)\s*(?:readonly\s+|writeonly\s+|coherent\s+)*buffer\s+([A-Za-z_][A-Za-z0-9_]*)\s*\{)");
    for (std::sregex_iterator it(combined.begin(), combined.end(), ssboRe), end; it != end; ++it) {
        const std::uint32_t binding = static_cast<std::uint32_t>(std::stoul((*it)[1].str()));
        const std::string name = (*it)[2].str();
        if (refl.storageBlocks.find(name) == refl.storageBlocks.end()) {
            StorageBlockInfo block;
            block.name = name;
            block.blockIndex = nextSsboIdx++;
            block.binding = binding;
            block.byteSize = 0;
            refl.storageBlocks.emplace(name, std::move(block));
        }
    }

    return refl;
}

class MockShaderProgram final : public IShaderProgram
{
public:
    MockShaderProgram(std::uint32_t id, const ShaderProgramDesc& desc, MockDeviceState* state)
        : m_id(id), m_debugName(desc.debugName), m_isCompute(!desc.computeSource.empty()),
          m_reflection(parseMockReflection(desc)), m_state(state)
    {
        if (m_state != nullptr) {
            if (m_state->failNextShaderCompile) {
                m_state->failNextShaderCompile = false;
                throw std::runtime_error("MockShaderProgram: simulated compile error");
            }
            if (m_state->failNextShaderLink) {
                m_state->failNextShaderLink = false;
                throw std::runtime_error("MockShaderProgram: simulated link error");
            }
        }
        if (m_isCompute && (!desc.vertexSource.empty() || !desc.fragmentSource.empty())) {
            throw std::runtime_error("MockShaderProgram: compute mixed with graphics stages");
        }
        if (!m_isCompute && (desc.vertexSource.empty() || desc.fragmentSource.empty())) {
            throw std::runtime_error("MockShaderProgram: missing vertex or fragment source");
        }
        if (m_state != nullptr) {
            ++m_state->liveShaders;
        }
    }

    ~MockShaderProgram() override
    {
        if (m_state != nullptr && m_state->liveShaders > 0) {
            --m_state->liveShaders;
        }
    }

    MockShaderProgram(const MockShaderProgram&) = delete;
    MockShaderProgram& operator=(const MockShaderProgram&) = delete;
    MockShaderProgram(MockShaderProgram&&) = delete;
    MockShaderProgram& operator=(MockShaderProgram&&) = delete;

    std::uint32_t nativeHandle() const noexcept override
    {
        return m_id;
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
    std::uint32_t m_id = 0;
    std::string m_debugName;
    bool m_isCompute = false;
    ShaderReflection m_reflection;
    MockDeviceState* m_state = nullptr;
};

class MockPipeline final : public IPipeline
{
public:
    MockPipeline(std::uint32_t id, GraphicsPipelineDesc desc, MockDeviceState* state)
        : m_id(id), m_isCompute(false), m_graphics(std::move(desc)), m_state(state)
    {
        if (!m_graphics.shader || m_graphics.shader->isCompute()) {
            throw std::runtime_error("MockPipeline: graphics pipeline requires graphics shader");
        }
        if (m_state != nullptr) {
            ++m_state->livePipelines;
        }
    }

    MockPipeline(std::uint32_t id, ComputePipelineDesc desc, MockDeviceState* state)
        : m_id(id), m_isCompute(true), m_compute(std::move(desc)), m_state(state)
    {
        if (!m_compute.shader || !m_compute.shader->isCompute()) {
            throw std::runtime_error("MockPipeline: compute pipeline requires compute shader");
        }
        if (m_state != nullptr) {
            ++m_state->livePipelines;
        }
    }

    ~MockPipeline() override
    {
        if (m_state != nullptr && m_state->livePipelines > 0) {
            --m_state->livePipelines;
        }
    }

    MockPipeline(const MockPipeline&) = delete;
    MockPipeline& operator=(const MockPipeline&) = delete;
    MockPipeline(MockPipeline&&) = delete;
    MockPipeline& operator=(MockPipeline&&) = delete;

    std::uint32_t nativeHandle() const noexcept override
    {
        return m_id;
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

private:
    std::uint32_t m_id = 0;
    bool m_isCompute = false;
    GraphicsPipelineDesc m_graphics;
    ComputePipelineDesc m_compute;
    MockDeviceState* m_state = nullptr;
};

class MockFramebuffer final : public IFramebuffer
{
public:
    MockFramebuffer(std::uint32_t id, FramebufferDesc desc, MockDeviceState* state)
        : m_id(id), m_desc(std::move(desc)), m_state(state)
    {
        if (m_desc.width == 0 && !m_desc.colorAttachments.empty() &&
            m_desc.colorAttachments[0].texture != nullptr) {
            m_desc.width = m_desc.colorAttachments[0].texture->width();
            m_desc.height = m_desc.colorAttachments[0].texture->height();
        } else if (m_desc.width == 0 && m_desc.hasDepth &&
                   m_desc.depthAttachment.texture != nullptr) {
            m_desc.width = m_desc.depthAttachment.texture->width();
            m_desc.height = m_desc.depthAttachment.texture->height();
        }
        m_clearRGBA = {0, 0, 0, 255};
        if (m_state != nullptr) {
            ++m_state->liveFramebuffers;
        }
    }

    ~MockFramebuffer() override
    {
        if (m_state != nullptr && m_state->liveFramebuffers > 0) {
            --m_state->liveFramebuffers;
        }
    }

    MockFramebuffer(const MockFramebuffer&) = delete;
    MockFramebuffer& operator=(const MockFramebuffer&) = delete;
    MockFramebuffer(MockFramebuffer&&) = delete;
    MockFramebuffer& operator=(MockFramebuffer&&) = delete;

    std::uint32_t nativeHandle() const noexcept override
    {
        return m_id;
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
        return m_desc.width > 0 && m_desc.height > 0;
    }

    void setClearColor(const glm::vec4& c)
    {
        auto toByte = [](float v) {
            return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
        };
        m_clearRGBA = {toByte(c.r), toByte(c.g), toByte(c.b), toByte(c.a)};
    }

    std::vector<std::uint8_t> readPixelsRGBA8(std::uint32_t /*attachmentIndex*/) const override
    {
        const std::size_t pixels = static_cast<std::size_t>(m_desc.width) * m_desc.height;
        std::vector<std::uint8_t> out(pixels * 4u);
        for (std::size_t i = 0; i < pixels; ++i) {
            out[i * 4u + 0u] = m_clearRGBA[0];
            out[i * 4u + 1u] = m_clearRGBA[1];
            out[i * 4u + 2u] = m_clearRGBA[2];
            out[i * 4u + 3u] = m_clearRGBA[3];
        }
        return out;
    }

    std::vector<float> readPixelsRGBA32F(std::uint32_t /*attachmentIndex*/) const override
    {
        const std::size_t pixels = static_cast<std::size_t>(m_desc.width) * m_desc.height;
        std::vector<float> out(pixels * 4u, 0.0f);
        return out;
    }

private:
    std::uint32_t m_id = 0;
    FramebufferDesc m_desc;
    std::array<std::uint8_t, 4> m_clearRGBA{};
    MockDeviceState* m_state = nullptr;
};

class MockTimerQuery final : public ITimerQuery
{
public:
    MockTimerQuery(std::uint32_t id, std::string name) : m_id(id), m_name(std::move(name)) {}

    ~MockTimerQuery() override = default;
    MockTimerQuery(const MockTimerQuery&) = delete;
    MockTimerQuery& operator=(const MockTimerQuery&) = delete;
    MockTimerQuery(MockTimerQuery&&) = delete;
    MockTimerQuery& operator=(MockTimerQuery&&) = delete;

    std::uint32_t nativeHandle() const noexcept override
    {
        return m_id;
    }
    const std::string& debugName() const noexcept override
    {
        return m_name;
    }
    void begin() override
    {
        m_active = true;
    }
    void end() override
    {
        if (m_active) {
            m_elapsedMs = 0.05;
            m_active = false;
        }
    }
    double elapsedMilliseconds() const override
    {
        return m_elapsedMs;
    }

private:
    std::uint32_t m_id = 0;
    std::string m_name;
    bool m_active = false;
    double m_elapsedMs = 0.0;
};

class MockCommandList final : public ICommandList
{
public:
    MockCommandList(MockDeviceState* state, StateCacheStats* cacheStats)
        : m_state(state), m_cache(cacheStats)
    {
    }

    void resetCache() noexcept
    {
        m_boundPipeline = 0;
        m_boundFbo = 0xFFFFFFFFu;
        m_boundTextures.fill(0);
        m_boundUbos.fill(0);
        m_boundSsbos.fill(0);
    }

    void beginRenderPass(const RenderPassClearDesc& desc) override
    {
        const std::uint32_t fboId =
            desc.framebuffer != nullptr ? desc.framebuffer->nativeHandle() : 0u;
        if (m_boundFbo == fboId) {
            ++m_cache->fboCacheHits;
        } else {
            m_boundFbo = fboId;
            ++m_cache->fboBinds;
        }
        if (desc.framebuffer != nullptr && desc.colorLoadOp == LoadOp::Clear) {
            static_cast<MockFramebuffer*>(desc.framebuffer)->setClearColor(desc.clearColor);
        }
        record("beginRenderPass");
    }

    void endRenderPass() override
    {
        record("endRenderPass");
    }

    void setViewport(const Viewport& /*viewport*/) override
    {
        record("setViewport");
    }

    void setScissor(const ScissorRect& /*rect*/) override
    {
        record("setScissor");
    }

    void bindPipeline(const IPipeline* pipeline) override
    {
        if (pipeline == nullptr) {
            return;
        }
        if (m_boundPipeline == pipeline->nativeHandle()) {
            ++m_cache->pipelineCacheHits;
            return;
        }
        m_boundPipeline = pipeline->nativeHandle();
        ++m_cache->pipelineBinds;
        record("bindPipeline");
    }

    void bindVertexBuffer(std::uint32_t /*binding*/, const IBuffer* buffer, std::size_t /*offset*/,
                          std::uint32_t /*stride*/) override
    {
        if (buffer != nullptr) {
            record("bindVertexBuffer");
        }
    }

    void bindIndexBuffer(const IBuffer* buffer, IndexType /*indexType*/) override
    {
        if (buffer != nullptr) {
            record("bindIndexBuffer");
        }
    }

    void bindUniformBuffer(std::uint32_t slot, const IBuffer* buffer, std::size_t /*offset*/,
                           std::size_t /*range*/) override
    {
        const std::uint32_t id = buffer != nullptr ? buffer->nativeHandle() : 0u;
        if (slot < m_boundUbos.size() && m_boundUbos[slot] == id) {
            ++m_cache->resourceCacheHits;
            return;
        }
        if (slot < m_boundUbos.size()) {
            m_boundUbos[slot] = id;
        }
        ++m_cache->resourceBinds;
        record("bindUniformBuffer");
    }

    void bindStorageBuffer(std::uint32_t slot, const IBuffer* buffer, std::size_t /*offset*/,
                           std::size_t /*range*/) override
    {
        const std::uint32_t id = buffer != nullptr ? buffer->nativeHandle() : 0u;
        if (slot < m_boundSsbos.size() && m_boundSsbos[slot] == id) {
            ++m_cache->resourceCacheHits;
            return;
        }
        if (slot < m_boundSsbos.size()) {
            m_boundSsbos[slot] = id;
        }
        ++m_cache->resourceBinds;
        record("bindStorageBuffer");
    }

    void bindTexture(std::uint32_t unit, const ITexture* texture,
                     const ISampler* /*sampler*/) override
    {
        const std::uint32_t id = texture != nullptr ? texture->nativeHandle() : 0u;
        if (unit < m_boundTextures.size() && m_boundTextures[unit] == id) {
            ++m_cache->resourceCacheHits;
            return;
        }
        if (unit < m_boundTextures.size()) {
            m_boundTextures[unit] = id;
        }
        ++m_cache->resourceBinds;
        record("bindTexture");
    }

    void bindImageTexture(std::uint32_t /*unit*/, const ITexture* /*texture*/,
                          std::uint32_t /*mipLevel*/, bool /*layered*/, std::uint32_t /*layer*/,
                          ImageAccess /*access*/, TextureFormat /*format*/) override
    {
        ++m_cache->resourceBinds;
        record("bindImageTexture");
    }

    void setUniformInt(std::int32_t loc, std::int32_t /*value*/) override
    {
        if (loc >= 0) {
            record("setUniformInt");
        }
    }
    void setUniformFloat(std::int32_t loc, float value) override
    {
        if (loc >= 0) {
            record("setUniformFloat");
            if (m_state != nullptr) {
                m_state->uniformFloats.push_back(value);
            }
        }
    }
    void setUniformVec2(std::int32_t loc, const glm::vec2& /*value*/) override
    {
        if (loc >= 0) {
            record("setUniformVec2");
        }
    }
    void setUniformVec3(std::int32_t loc, const glm::vec3& /*value*/) override
    {
        if (loc >= 0) {
            record("setUniformVec3");
        }
    }
    void setUniformVec4(std::int32_t loc, const glm::vec4& /*value*/) override
    {
        if (loc >= 0) {
            record("setUniformVec4");
        }
    }
    void setUniformMat4(std::int32_t loc, const glm::mat4& value) override
    {
        if (loc >= 0) {
            record("setUniformMat4");
            if (m_state != nullptr) {
                m_state->uniformMat4s.push_back(value);
            }
        }
    }

    void draw(std::uint32_t vertexCount, std::uint32_t instanceCount, std::uint32_t /*firstVertex*/,
              std::uint32_t /*firstInstance*/) override
    {
        if (vertexCount == 0 || instanceCount == 0 || m_boundPipeline == 0) {
            return;
        }
        if (m_state != nullptr) {
            ++m_state->drawCalls;
            m_state->drawnInstances += instanceCount;
        }
        record("draw");
    }

    void drawIndexed(std::uint32_t indexCount, std::uint32_t instanceCount,
                     std::size_t /*indexByteOffset*/, std::int32_t /*baseVertex*/,
                     std::uint32_t /*firstInstance*/) override
    {
        if (indexCount == 0 || instanceCount == 0 || m_boundPipeline == 0) {
            return;
        }
        if (m_state != nullptr) {
            ++m_state->drawCalls;
            m_state->drawnInstances += instanceCount;
        }
        record("drawIndexed");
    }

    void drawIndexedIndirect(const IBuffer* indirectBuffer, std::size_t /*byteOffset*/,
                             std::uint32_t drawCount, std::uint32_t /*stride*/) override
    {
        if (indirectBuffer == nullptr || drawCount == 0 || m_boundPipeline == 0) {
            return;
        }
        if (m_state != nullptr) {
            ++m_state->drawCalls;
        }
        record("drawIndexedIndirect");
    }

    void drawIndexedIndirectCount(const IBuffer* indirectBuffer, std::size_t /*byteOffset*/,
                                  const IBuffer* countBuffer, std::size_t /*countByteOffset*/,
                                  std::uint32_t maxDrawCount, std::uint32_t /*stride*/) override
    {
        if (indirectBuffer == nullptr || countBuffer == nullptr || maxDrawCount == 0 ||
            m_boundPipeline == 0) {
            return;
        }
        if (m_state != nullptr) {
            ++m_state->drawCalls;
        }
        record("drawIndexedIndirectCount");
    }

    void dispatchCompute(std::uint32_t groupsX, std::uint32_t groupsY,
                         std::uint32_t groupsZ) override
    {
        if (groupsX == 0 || groupsY == 0 || groupsZ == 0 || m_boundPipeline == 0) {
            return;
        }
        if (m_state != nullptr) {
            ++m_state->computeDispatches;
        }
        record("dispatchCompute");
    }

    void memoryBarrier(MemoryBarrierFlags /*flags*/) override
    {
        record("memoryBarrier");
    }

    void blitFramebuffer(const IFramebuffer* /*src*/, const IFramebuffer* /*dst*/,
                         std::uint32_t /*srcW*/, std::uint32_t /*srcH*/, std::uint32_t /*dstW*/,
                         std::uint32_t /*dstH*/, bool /*blitColor*/, bool /*blitDepth*/,
                         FilterMode /*filter*/) override
    {
        record("blitFramebuffer");
    }

    void pushDebugGroup(std::string_view label) override
    {
        record(std::string("pushDebugGroup:") + std::string(label));
    }

    void popDebugGroup() override
    {
        record("popDebugGroup");
    }

private:
    void record(std::string cmd)
    {
        if (m_state != nullptr) {
            m_state->recordedCommands.push_back(std::move(cmd));
        }
    }

    MockDeviceState* m_state = nullptr;
    StateCacheStats* m_cache = nullptr;
    std::uint32_t m_boundPipeline = 0;
    std::uint32_t m_boundFbo = 0xFFFFFFFFu;
    std::array<std::uint32_t, 32> m_boundTextures{};
    std::array<std::uint32_t, 16> m_boundUbos{};
    std::array<std::uint32_t, 16> m_boundSsbos{};
};

class MockDevice final : public IDevice
{
public:
    explicit MockDevice(MockDeviceState* sharedState)
        : m_externalState(sharedState != nullptr ? sharedState : &m_ownedState),
          m_cmd(m_externalState, &m_cacheStats)
    {
        m_caps.backend = BackendType::Mock;
        m_caps.vendor = "GameEngine";
        m_caps.renderer = "MockDevice 4.6";
        m_caps.version = "4.6.0 Mock";
        m_caps.majorVersion = 4;
        m_caps.minorVersion = 6;
        m_caps.maxSamples = 8;
        m_caps.maxAnisotropy = 16.0f;
        m_caps.supportsBC7 = true;
        m_caps.supportsBC5 = true;
        m_caps.supportsPersistentMapping = true;
        m_caps.supportsCompute = true;
        m_caps.supportsDebugOutput = true;
    }

    BackendType backend() const noexcept override
    {
        return BackendType::Mock;
    }
    const DeviceCapabilities& capabilities() const noexcept override
    {
        return m_caps;
    }

    std::shared_ptr<IBuffer> createBuffer(const BufferDesc& desc, const void* initialData) override
    {
        return std::make_shared<MockBuffer>(++m_nextId, desc, initialData, m_externalState);
    }

    std::shared_ptr<ITexture> createTexture(const TextureDesc& desc, const void* initialData,
                                            std::size_t initialByteSize) override
    {
        return std::make_shared<MockTexture>(++m_nextId, desc, initialData, initialByteSize,
                                             m_externalState);
    }

    std::shared_ptr<ISampler> createSampler(const SamplerDesc& desc) override
    {
        return std::make_shared<MockSampler>(++m_nextId, desc, m_externalState);
    }

    std::shared_ptr<IShaderProgram> createShaderProgram(const ShaderProgramDesc& desc) override
    {
        return std::make_shared<MockShaderProgram>(++m_nextId, desc, m_externalState);
    }

    std::shared_ptr<IPipeline> createGraphicsPipeline(const GraphicsPipelineDesc& desc) override
    {
        return std::make_shared<MockPipeline>(++m_nextId, desc, m_externalState);
    }

    std::shared_ptr<IPipeline> createComputePipeline(const ComputePipelineDesc& desc) override
    {
        return std::make_shared<MockPipeline>(++m_nextId, desc, m_externalState);
    }

    std::shared_ptr<IFramebuffer> createFramebuffer(const FramebufferDesc& desc) override
    {
        return std::make_shared<MockFramebuffer>(++m_nextId, desc, m_externalState);
    }

    std::shared_ptr<ITimerQuery> createTimerQuery(const std::string& debugName) override
    {
        return std::make_shared<MockTimerQuery>(++m_nextId, debugName);
    }

    ICommandList& immediateCommandList() override
    {
        return m_cmd;
    }

    std::vector<std::uint8_t> readDefaultFramebufferRGBA8(std::uint32_t width,
                                                          std::uint32_t height) const override
    {
        return std::vector<std::uint8_t>(static_cast<std::size_t>(width) * height * 4u, 0u);
    }

    void finish() override {}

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
        m_cmd.resetCache();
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
        return m_debugErrors;
    }
    void resetDebugErrorCount() noexcept override
    {
        m_debugErrors = 0;
    }

    void injectInvalidApiCallForTesting() override
    {
        if (m_errorChecking) {
            ++m_debugErrors;
            GE_LOG_ERROR("MockDevice: injected invalid API call error");
        }
    }

private:
    MockDeviceState m_ownedState{};
    MockDeviceState* m_externalState = nullptr;
    DeviceCapabilities m_caps{};
    StateCacheStats m_cacheStats{};
    MockCommandList m_cmd;
    std::uint32_t m_nextId = 0;
    bool m_errorChecking = false;
    std::uint64_t m_debugErrors = 0;
};

} // namespace

std::unique_ptr<IDevice> createMockDevice(MockDeviceState* sharedState)
{
    return std::make_unique<MockDevice>(sharedState);
}

} // namespace ge::rhi
