// engine/src/render/frame_graph.cpp
// M3-04 FrameGraph implementation.
#include "render/frame_graph.h"

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <utility>

namespace ge::render
{

// ---------------------------------------------------------------------------
// TransientResourcePool
// ---------------------------------------------------------------------------
std::shared_ptr<rhi::ITexture> TransientResourcePool::acquireTexture(const rhi::TextureDesc& desc)
{
    for (auto it = m_freeTextures.begin(); it != m_freeTextures.end(); ++it) {
        if (it->desc == desc) {
            auto tex = std::move(it->texture);
            m_freeTextures.erase(it);
            ++m_inUseTextures;
            return tex;
        }
    }
    auto tex = m_device.createTexture(desc);
    ++m_totalTexturesCreated;
    ++m_inUseTextures;
    return tex;
}

void TransientResourcePool::releaseTexture(const rhi::TextureDesc& desc,
                                           std::shared_ptr<rhi::ITexture> tex)
{
    if (!tex) {
        return;
    }
    if (m_inUseTextures > 0) {
        --m_inUseTextures;
    }
    m_freeTextures.push_back(ParkedTexture{desc, std::move(tex)});
}

std::shared_ptr<rhi::IBuffer> TransientResourcePool::acquireBuffer(const rhi::BufferDesc& desc)
{
    for (auto it = m_freeBuffers.begin(); it != m_freeBuffers.end(); ++it) {
        if (it->desc.size >= desc.size && it->desc.usage == desc.usage &&
            it->desc.memoryAccess == desc.memoryAccess) {
            auto buf = std::move(it->buffer);
            m_freeBuffers.erase(it);
            return buf;
        }
    }
    return m_device.createBuffer(desc);
}

void TransientResourcePool::releaseBuffer(const rhi::BufferDesc& desc,
                                          std::shared_ptr<rhi::IBuffer> buf)
{
    if (buf) {
        m_freeBuffers.push_back(ParkedBuffer{desc, std::move(buf)});
    }
}

std::shared_ptr<rhi::ITimerQuery> TransientResourcePool::acquireTimer(const std::string& passName)
{
    if (const auto it = m_timers.find(passName); it != m_timers.end()) {
        return it->second;
    }
    auto timer = m_device.createTimerQuery("FGPass:" + passName);
    m_timers.emplace(passName, timer);
    return timer;
}

rhi::IFramebuffer* TransientResourcePool::acquireFramebuffer(const rhi::FramebufferDesc& desc)
{
    std::string key = std::to_string(desc.width) + "x" + std::to_string(desc.height);
    for (const auto& ca : desc.colorAttachments) {
        key += "|C:";
        key += std::to_string(ca.texture ? ca.texture->resourceUid() : 0ull);
        key += ':';
        key += std::to_string(ca.mipLevel);
        key += ':';
        key += std::to_string(ca.layer);
    }
    if (desc.hasDepth && desc.depthAttachment.texture) {
        key += "|D:";
        key += std::to_string(desc.depthAttachment.texture->resourceUid());
        key += ':';
        key += std::to_string(desc.depthAttachment.mipLevel);
        key += ':';
        key += std::to_string(desc.depthAttachment.layer);
    }
    if (const auto it = m_framebuffers.find(key); it != m_framebuffers.end()) {
        return it->second.get();
    }
    auto created = m_device.createFramebuffer(desc);
    rhi::IFramebuffer* raw = created.get();
    m_framebuffers.emplace(std::move(key), std::move(created));
    return raw;
}

void TransientResourcePool::clear()
{
    m_freeTextures.clear();
    m_freeBuffers.clear();
    m_timers.clear();
    m_framebuffers.clear();
    m_inUseTextures = 0;
    m_totalTexturesCreated = 0;
}

// ---------------------------------------------------------------------------
// FrameGraphResources
// ---------------------------------------------------------------------------
rhi::ITexture* FrameGraphResources::getTexture(FrameGraphResourceHandle handle) const
{
    if (!handle.valid() || handle.index >= m_graph.m_resources.size()) {
        return nullptr;
    }
    return m_graph.m_resources[handle.index].physicalTexture.get();
}

std::shared_ptr<rhi::ITexture>
FrameGraphResources::getSharedTexture(FrameGraphResourceHandle handle) const
{
    if (!handle.valid() || handle.index >= m_graph.m_resources.size()) {
        return nullptr;
    }
    return m_graph.m_resources[handle.index].physicalTexture;
}

rhi::IBuffer* FrameGraphResources::getBuffer(FrameGraphResourceHandle handle) const
{
    if (!handle.valid() || handle.index >= m_graph.m_resources.size()) {
        return nullptr;
    }
    return m_graph.m_resources[handle.index].physicalBuffer.get();
}

std::shared_ptr<rhi::IBuffer>
FrameGraphResources::getSharedBuffer(FrameGraphResourceHandle handle) const
{
    if (!handle.valid() || handle.index >= m_graph.m_resources.size()) {
        return nullptr;
    }
    return m_graph.m_resources[handle.index].physicalBuffer;
}

rhi::IFramebuffer* FrameGraphResources::acquireFramebuffer(const rhi::FramebufferDesc& desc) const
{
    return m_graph.m_pool.acquireFramebuffer(desc);
}

// ---------------------------------------------------------------------------
// FrameGraphBuilder
// ---------------------------------------------------------------------------
FrameGraphResourceHandle FrameGraphBuilder::createTexture(const std::string& name,
                                                          const rhi::TextureDesc& desc)
{
    const auto idx = static_cast<std::uint32_t>(m_graph.m_resources.size());
    FrameGraph::ResourceNode res;
    res.name = name;
    res.kind = FrameGraph::ResourceKind::Texture;
    res.imported = false;
    res.textureDesc = desc;
    if (res.textureDesc.debugName.empty()) {
        res.textureDesc.debugName = "FG:" + name;
    }
    res.producerPass = m_passIndex;
    m_graph.m_resources.push_back(std::move(res));

    const FrameGraphResourceHandle handle{idx};
    m_graph.m_passes[m_passIndex].creates.push_back(handle);
    m_graph.m_passes[m_passIndex].writes.push_back(handle);
    return handle;
}

FrameGraphResourceHandle FrameGraphBuilder::createBuffer(const std::string& name,
                                                         const rhi::BufferDesc& desc)
{
    const auto idx = static_cast<std::uint32_t>(m_graph.m_resources.size());
    FrameGraph::ResourceNode res;
    res.name = name;
    res.kind = FrameGraph::ResourceKind::Buffer;
    res.imported = false;
    res.bufferDesc = desc;
    if (res.bufferDesc.debugName.empty()) {
        res.bufferDesc.debugName = "FG:" + name;
    }
    res.producerPass = m_passIndex;
    m_graph.m_resources.push_back(std::move(res));

    const FrameGraphResourceHandle handle{idx};
    m_graph.m_passes[m_passIndex].creates.push_back(handle);
    m_graph.m_passes[m_passIndex].writes.push_back(handle);
    return handle;
}

FrameGraphResourceHandle FrameGraphBuilder::read(FrameGraphResourceHandle handle)
{
    if (!handle.valid() || handle.index >= m_graph.m_resources.size()) {
        throw std::runtime_error("FrameGraphBuilder::read: invalid resource handle");
    }
    m_graph.m_passes[m_passIndex].reads.push_back(handle);
    return handle;
}

FrameGraphResourceHandle FrameGraphBuilder::write(FrameGraphResourceHandle handle)
{
    if (!handle.valid() || handle.index >= m_graph.m_resources.size()) {
        throw std::runtime_error("FrameGraphBuilder::write: invalid resource handle");
    }
    auto& res = m_graph.m_resources[handle.index];
    if (res.producerPass == 0xFFFFFFFFu) {
        res.producerPass = m_passIndex;
    }
    // Writing an imported resource implies an external side effect.
    if (res.imported) {
        m_graph.m_passes[m_passIndex].sideEffect = true;
    }
    m_graph.m_passes[m_passIndex].writes.push_back(handle);
    return handle;
}

void FrameGraphBuilder::setSideEffect(bool hasSideEffect)
{
    m_graph.m_passes[m_passIndex].sideEffect = hasSideEffect;
}

// ---------------------------------------------------------------------------
// FrameGraph
// ---------------------------------------------------------------------------
FrameGraph::FrameGraph(TransientResourcePool& pool) : m_pool(pool) {}

void FrameGraph::reset()
{
    m_resources.clear();
    m_passes.clear();
    m_compiled = false;
    m_peakActiveTransientTextures = 0;
}

FrameGraphResourceHandle FrameGraph::importTexture(const std::string& name,
                                                   std::shared_ptr<rhi::ITexture> texture)
{
    if (!texture) {
        throw std::runtime_error("FrameGraph::importTexture: null texture (" + name + ")");
    }
    const auto idx = static_cast<std::uint32_t>(m_resources.size());
    ResourceNode res;
    res.name = name;
    res.kind = ResourceKind::Texture;
    res.imported = true;
    res.textureDesc = texture->desc();
    res.physicalTexture = std::move(texture);
    m_resources.push_back(std::move(res));
    return FrameGraphResourceHandle{idx};
}

FrameGraphResourceHandle FrameGraph::importBuffer(const std::string& name,
                                                  std::shared_ptr<rhi::IBuffer> buffer)
{
    if (!buffer) {
        throw std::runtime_error("FrameGraph::importBuffer: null buffer (" + name + ")");
    }
    const auto idx = static_cast<std::uint32_t>(m_resources.size());
    ResourceNode res;
    res.name = name;
    res.kind = ResourceKind::Buffer;
    res.imported = true;
    res.bufferDesc = buffer->desc();
    res.physicalBuffer = std::move(buffer);
    m_resources.push_back(std::move(res));
    return FrameGraphResourceHandle{idx};
}

void FrameGraph::markOutput(FrameGraphResourceHandle handle)
{
    if (!handle.valid() || handle.index >= m_resources.size()) {
        throw std::runtime_error("FrameGraph::markOutput: invalid handle");
    }
    m_resources[handle.index].exportedOutput = true;
}

void FrameGraph::compile()
{
    for (auto& r : m_resources) {
        r.refCount = r.exportedOutput ? 1u : 0u;
        r.firstPass = 0xFFFFFFFFu;
        r.lastPass = 0;
    }

    for (auto& p : m_passes) {
        p.refCount = 0;
        p.alive = false;
    }

    // Count resource references from pass reads and pass write outputs
    for (const auto& p : m_passes) {
        for (const auto h : p.reads) {
            ++m_resources[h.index].refCount;
        }
    }
    for (auto& p : m_passes) {
        for (const auto h : p.writes) {
            p.refCount += m_resources[h.index].refCount;
        }
    }

    // Dead-pass culling stack: drop passes with refCount == 0 and !sideEffect,
    // decrementing upstream resource & producer pass refCounts transitively.
    std::vector<std::uint32_t> deadStack;
    for (std::uint32_t i = 0; i < m_passes.size(); ++i) {
        if (m_passes[i].refCount == 0 && !m_passes[i].sideEffect) {
            deadStack.push_back(i);
        }
    }

    while (!deadStack.empty()) {
        const std::uint32_t deadIdx = deadStack.back();
        deadStack.pop_back();
        const auto& deadPass = m_passes[deadIdx];
        for (const auto readHandle : deadPass.reads) {
            auto& res = m_resources[readHandle.index];
            if (res.refCount > 0) {
                --res.refCount;
                if (res.refCount == 0 && res.producerPass != 0xFFFFFFFFu) {
                    auto& prod = m_passes[res.producerPass];
                    if (prod.refCount > 0) {
                        --prod.refCount;
                        if (prod.refCount == 0 && !prod.sideEffect) {
                            deadStack.push_back(res.producerPass);
                        }
                    }
                }
            }
        }
    }

    // Mark surviving passes and compute exact [firstPass, lastPass] lifetimes
    for (std::uint32_t passIdx = 0; passIdx < m_passes.size(); ++passIdx) {
        auto& pass = m_passes[passIdx];
        pass.alive = (pass.refCount > 0) || pass.sideEffect;
        if (!pass.alive) {
            continue;
        }
        auto touch = [&](FrameGraphResourceHandle h) {
            auto& r = m_resources[h.index];
            r.firstPass = std::min(r.firstPass, passIdx);
            r.lastPass = std::max(r.lastPass, passIdx);
        };
        for (const auto h : pass.creates) {
            touch(h);
        }
        for (const auto h : pass.reads) {
            touch(h);
        }
        for (const auto h : pass.writes) {
            touch(h);
        }
    }

    m_compiled = true;
}

std::size_t FrameGraph::compiledPassCount() const noexcept
{
    std::size_t n = 0;
    for (const auto& p : m_passes) {
        if (p.alive) {
            ++n;
        }
    }
    return n;
}

void FrameGraph::execute(rhi::ICommandList& cmd)
{
    if (!m_compiled) {
        compile();
    }

    // Build per-pass transient acquire and release lists from [firstPass, lastPass]
    std::vector<std::vector<std::uint32_t>> acquiresPerPass(m_passes.size());
    std::vector<std::vector<std::uint32_t>> releasesPerPass(m_passes.size());

    for (std::uint32_t rIdx = 0; rIdx < m_resources.size(); ++rIdx) {
        const auto& r = m_resources[rIdx];
        if (r.imported || r.firstPass == 0xFFFFFFFFu) {
            continue;
        }
        acquiresPerPass[r.firstPass].push_back(rIdx);
        if (!r.exportedOutput) {
            releasesPerPass[r.lastPass].push_back(rIdx);
        }
    }

    m_timings.clear();
    m_timings.reserve(m_passes.size());

    std::size_t activeTransientTextures = 0;
    m_peakActiveTransientTextures = 0;

    const FrameGraphResources view(*this);

    for (std::uint32_t passIdx = 0; passIdx < m_passes.size(); ++passIdx) {
        const auto& pass = m_passes[passIdx];
        if (!pass.alive) {
            m_timings.push_back(PassTiming{pass.name, 0.0, 0.0, true});
            continue;
        }

        for (const std::uint32_t rIdx : acquiresPerPass[passIdx]) {
            auto& res = m_resources[rIdx];
            if (res.kind == ResourceKind::Texture) {
                res.physicalTexture = m_pool.acquireTexture(res.textureDesc);
                ++activeTransientTextures;
                m_peakActiveTransientTextures =
                    std::max(m_peakActiveTransientTextures, activeTransientTextures);
            } else {
                res.physicalBuffer = m_pool.acquireBuffer(res.bufferDesc);
            }
        }

        auto gpuTimer = m_pool.acquireTimer(pass.name);
        const bool sampleGpuThisFrame = (m_gpuTimerSampleInterval <= 1u) ||
                                        ((m_executionCount % m_gpuTimerSampleInterval) == 0u);
        const auto cpuStart = std::chrono::steady_clock::now();
        {
            const rhi::ScopedDebugGroup debugScope(cmd, pass.name);
            if (sampleGpuThisFrame) {
                gpuTimer->begin();
            }
            if (pass.execute) {
                pass.execute(view, cmd);
            }
            if (sampleGpuThisFrame) {
                gpuTimer->end();
            }
        }
        const auto cpuEnd = std::chrono::steady_clock::now();
        const double cpuMs = std::chrono::duration<double, std::milli>(cpuEnd - cpuStart).count();

        m_timings.push_back(PassTiming{pass.name, cpuMs, gpuTimer->elapsedMilliseconds(), false});

        for (const std::uint32_t rIdx : releasesPerPass[passIdx]) {
            auto& res = m_resources[rIdx];
            if (res.kind == ResourceKind::Texture) {
                m_pool.releaseTexture(res.textureDesc, std::move(res.physicalTexture));
                if (activeTransientTextures > 0) {
                    --activeTransientTextures;
                }
            } else {
                m_pool.releaseBuffer(res.bufferDesc, std::move(res.physicalBuffer));
            }
        }
    }

    // Recycle any exported transient resources at the end of frame execution
    // unless caller grabbed a shared_ptr via getSharedTexture during a pass.
    for (auto& res : m_resources) {
        if (!res.imported && res.exportedOutput) {
            if (res.kind == ResourceKind::Texture && res.physicalTexture) {
                m_pool.releaseTexture(res.textureDesc, std::move(res.physicalTexture));
            } else if (res.kind == ResourceKind::Buffer && res.physicalBuffer) {
                m_pool.releaseBuffer(res.bufferDesc, std::move(res.physicalBuffer));
            }
        }
    }
    ++m_executionCount;
}

} // namespace ge::render
