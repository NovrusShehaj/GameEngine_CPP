// engine/src/render/imgui_layer.cpp
// M3-09 Dear ImGui RHI backend & CPU/GPU frame stats overlay.
//
// Invariant: uses `ImGui_ImplGlfw_InitForOther` (zero OpenGL calls in GLFW
// backend) and renders ImDrawData exclusively through `ge::rhi::ICommandList`.
#include "render/imgui_layer.h"

#include "core/window.h"

#include <imgui.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <backends/imgui_impl_glfw.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <unordered_map>
#include <utility>

namespace ge::render
{

namespace
{

const char* kImGuiVertGlsl = R"(#version 460 core
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 aColor;

uniform mat4 uProjMatrix;

out vec2 vUV;
out vec4 vColor;

void main() {
    vUV = aUV;
    vColor = aColor;
    gl_Position = uProjMatrix * vec4(aPos, 0.0, 1.0);
}
)";

const char* kImGuiFragGlsl = R"(#version 460 core
layout(binding = 0) uniform sampler2D uFontTex;

in vec2 vUV;
in vec4 vColor;
out vec4 FragColor;

void main() {
    FragColor = vColor * texture(uFontTex, vUV);
}
)";

} // namespace

struct ImGuiLayer::Impl {
    rhi::IDevice& device;
    ImGuiContext* context = nullptr;
    bool hasGlfwBackend = false;

    std::unordered_map<int, std::shared_ptr<rhi::ITexture>> managedTextures;
    std::unordered_map<std::uint32_t, rhi::ITexture*> texByNativeHandle;
    std::unordered_map<std::uint32_t, std::shared_ptr<rhi::ITexture>> userTextures;
    std::string iniFilename;
    std::shared_ptr<rhi::ISampler> fontSampler;
    std::shared_ptr<ShaderVariant> shader;
    std::shared_ptr<rhi::IPipeline> pipeline;
    std::shared_ptr<rhi::IBuffer> vertexBuffer;
    std::shared_ptr<rhi::IBuffer> indexBuffer;
    std::size_t vbCapacityBytes = 0;
    std::size_t ibCapacityBytes = 0;
    std::int32_t locProjMatrix = -1;

    std::array<float, 120> frameMsHistory{};
    std::size_t historyOffset = 0;
    float lastDeltaMs = 16.67f;

    Impl(rhi::IDevice& dev, ShaderSystem& shaders, Window* window, const ImGuiLayerOptions& options)
        : device(dev), iniFilename(options.iniFilename)
    {
        IMGUI_CHECKVERSION();
        context = ImGui::CreateContext();
        ImGui::SetCurrentContext(context);

        ImGuiIO& io = ImGui::GetIO();
        // No imgui.ini in the working directory unless a tool asks for one.
        io.IniFilename = iniFilename.empty() ? nullptr : iniFilename.c_str();
        const auto enable = [&io](int flag) {
            io.ConfigFlags = static_cast<ImGuiConfigFlags>(static_cast<unsigned>(io.ConfigFlags) |
                                                           static_cast<unsigned>(flag));
        };
        if (options.docking) {
            enable(ImGuiConfigFlags_DockingEnable);
        }
        if (options.gamepadNav) {
            enable(ImGuiConfigFlags_NavEnableGamepad);
        }
        if (options.keyboardNav) {
            enable(ImGuiConfigFlags_NavEnableKeyboard);
        }
        io.BackendRendererName = "ge_rhi_gl46";
        const unsigned int flags =
            static_cast<unsigned int>(io.BackendFlags) |
            static_cast<unsigned int>(ImGuiBackendFlags_RendererHasVtxOffset) |
            static_cast<unsigned int>(ImGuiBackendFlags_RendererHasTextures);
        io.BackendFlags = static_cast<ImGuiBackendFlags>(flags);

        ImGui::StyleColorsDark();
        ImGuiStyle& style = ImGui::GetStyle();
        style.WindowRounding = 5.0f;
        style.FrameRounding = 3.0f;
        style.Alpha = 0.93f;

        if (window != nullptr && window->nativeHandle() != nullptr) {
            ImGui_ImplGlfw_InitForOther(static_cast<GLFWwindow*>(window->nativeHandle()), true);
            hasGlfwBackend = true;
        }

        // Font & user textures are uploaded dynamically via ImGuiBackendFlags_RendererHasTextures.

        rhi::SamplerDesc sd;
        sd.minFilter = rhi::FilterMode::Linear;
        sd.magFilter = rhi::FilterMode::Linear;
        sd.useMipmaps = false;
        sd.wrapU = rhi::WrapMode::ClampToEdge;
        sd.wrapV = rhi::WrapMode::ClampToEdge;
        sd.debugName = "ImGui:Sampler";
        fontSampler = device.createSampler(sd);

        shader = shaders.compileGraphicsFromSource("ImGui:UI", kImGuiVertGlsl, kImGuiFragGlsl);
        locProjMatrix = shader->uniformLocation("uProjMatrix");

        rhi::GraphicsPipelineDesc pd;
        pd.shader = shader->sharedProgram();
        pd.topology = rhi::PrimitiveTopology::Triangles;
        pd.vertexLayout.bindings = {{0, sizeof(ImDrawVert), false}};
        pd.vertexLayout.attributes = {
            {0, 0, rhi::VertexFormat::Float2,
             static_cast<std::uint32_t>(offsetof(ImDrawVert, pos))},
            {1, 0, rhi::VertexFormat::Float2, static_cast<std::uint32_t>(offsetof(ImDrawVert, uv))},
            {2, 0, rhi::VertexFormat::UByte4Norm,
             static_cast<std::uint32_t>(offsetof(ImDrawVert, col))},
        };
        pd.raster.cullMode = rhi::CullMode::None;
        pd.raster.scissorEnable = true;
        pd.depthStencil.depthTestEnable = false;
        pd.depthStencil.depthWriteEnable = false;
        pd.blend.blendEnable = true;
        pd.blend.srcColorFactor = rhi::BlendFactor::SrcAlpha;
        pd.blend.dstColorFactor = rhi::BlendFactor::OneMinusSrcAlpha;
        pd.blend.srcAlphaFactor = rhi::BlendFactor::One;
        pd.blend.dstAlphaFactor = rhi::BlendFactor::OneMinusSrcAlpha;
        pd.debugName = "Pipeline:ImGui";
        pipeline = device.createGraphicsPipeline(pd);

        ensureBuffers(65536, 65536);
    }

    ~Impl()
    {
        if (context != nullptr) {
            ImGui::SetCurrentContext(context);
            if (hasGlfwBackend) {
                ImGui_ImplGlfw_Shutdown();
            }
            ImGui::DestroyContext(context);
            context = nullptr;
        }
    }
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    void ensureBuffers(std::size_t reqVbBytes, std::size_t reqIbBytes)
    {
        if (!vertexBuffer || reqVbBytes > vbCapacityBytes) {
            vbCapacityBytes = std::max(reqVbBytes * 2u, std::size_t(65536));
            rhi::BufferDesc d;
            d.size = vbCapacityBytes;
            d.usage = rhi::BufferUsage::Vertex;
            d.memoryAccess = rhi::MemoryAccess::CpuToGpuDynamic;
            d.debugName = "ImGui:VBO";
            vertexBuffer = device.createBuffer(d);
        }
        if (!indexBuffer || reqIbBytes > ibCapacityBytes) {
            ibCapacityBytes = std::max(reqIbBytes * 2u, std::size_t(65536));
            rhi::BufferDesc d;
            d.size = ibCapacityBytes;
            d.usage = rhi::BufferUsage::Index;
            d.memoryAccess = rhi::MemoryAccess::CpuToGpuDynamic;
            d.debugName = "ImGui:IBO";
            indexBuffer = device.createBuffer(d);
        }
    }

    void updateImTexture(ImTextureData* tex)
    {
        if (tex == nullptr) {
            return;
        }
        if (tex->Status == ImTextureStatus_WantCreate ||
            tex->Status == ImTextureStatus_WantUpdates) {
            const void* pixels = tex->GetPixels();
            const auto w = static_cast<std::uint32_t>(std::max(1, tex->Width));
            const auto h = static_cast<std::uint32_t>(std::max(1, tex->Height));
            const std::size_t bytes = static_cast<std::size_t>(w) * h * 4u;
            auto it = managedTextures.find(tex->UniqueID);
            if (it == managedTextures.end() || it->second->width() != w ||
                it->second->height() != h) {
                rhi::TextureDesc td;
                td.dimension = rhi::TextureDimension::Tex2D;
                td.format = rhi::TextureFormat::RGBA8_UNORM;
                td.width = w;
                td.height = h;
                td.mipLevels = 1;
                td.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
                td.debugName = "ImGui:ManagedAtlas_" + std::to_string(tex->UniqueID);
                auto created = device.createTexture(td, pixels, bytes);
                texByNativeHandle[created->nativeHandle()] = created.get();
                tex->SetTexID(static_cast<ImTextureID>(created->nativeHandle()));
                managedTextures[tex->UniqueID] = std::move(created);
            } else {
                it->second->uploadMip(0, 0, pixels, bytes);
            }
            tex->SetStatus(ImTextureStatus_OK);
        } else if (tex->Status == ImTextureStatus_WantDestroy) {
            if (const auto it = managedTextures.find(tex->UniqueID); it != managedTextures.end()) {
                texByNativeHandle.erase(it->second->nativeHandle());
                managedTextures.erase(it);
            }
            tex->SetTexID(ImTextureID_Invalid);
            tex->SetStatus(ImTextureStatus_Destroyed);
        }
    }
};

ImGuiLayer::ImGuiLayer(rhi::IDevice& device, ShaderSystem& shaders, Window* window,
                       const ImGuiLayerOptions& options)
    : m_impl(std::make_unique<Impl>(device, shaders, window, options))
{
}

std::uint64_t ImGuiLayer::textureId(const std::shared_ptr<rhi::ITexture>& texture)
{
    if (!texture) {
        return 0;
    }
    const std::uint32_t handle = texture->nativeHandle();
    m_impl->userTextures[handle] = texture;
    m_impl->texByNativeHandle[handle] = texture.get();
    return handle;
}

void ImGuiLayer::releaseTexture(const std::shared_ptr<rhi::ITexture>& texture)
{
    if (!texture) {
        return;
    }
    const std::uint32_t handle = texture->nativeHandle();
    if (m_impl->userTextures.erase(handle) != 0u) {
        m_impl->texByNativeHandle.erase(handle);
    }
}

void* ImGuiLayer::context() const noexcept
{
    return m_impl->context;
}

void ImGuiLayer::makeCurrent() const
{
    ImGui::SetCurrentContext(m_impl->context);
}

ImGuiLayer::~ImGuiLayer() = default;

void ImGuiLayer::beginFrame(std::uint32_t displayWidth, std::uint32_t displayHeight,
                            float deltaSeconds)
{
    ImGui::SetCurrentContext(m_impl->context);
    if (m_impl->hasGlfwBackend) {
        ImGui_ImplGlfw_NewFrame();
    } else {
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(static_cast<float>(std::max(1u, displayWidth)),
                                static_cast<float>(std::max(1u, displayHeight)));
        io.DeltaTime = std::max(1e-4f, deltaSeconds);
    }
    m_impl->lastDeltaMs = std::max(0.01f, deltaSeconds * 1000.0f);
    m_impl->frameMsHistory[m_impl->historyOffset] = m_impl->lastDeltaMs;
    m_impl->historyOffset = (m_impl->historyOffset + 1u) % m_impl->frameMsHistory.size();

    ImGui::NewFrame();
}

void ImGuiLayer::drawStatsAndControlsOverlay(const FrameRenderStats& stats,
                                             SceneRendererConfig& config,
                                             bool* outRequestShaderReload,
                                             bool* outRequestScreenshot)
{
    ImGui::SetCurrentContext(m_impl->context);
    ImGui::SetNextWindowPos(ImVec2(12.0f, 12.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(375.0f, 460.0f), ImGuiCond_FirstUseEver);

    if (ImGui::Begin("Engine Renderer v1 (M3)")) {
        const float fps = 1000.0f / std::max(0.05f, m_impl->lastDeltaMs);
        ImGui::Text("Frame: %.2f ms (%.1f FPS) | GPU: %.2f ms",
                    static_cast<double>(m_impl->lastDeltaMs), static_cast<double>(fps),
                    stats.totalGpuMs);
        ImGui::PlotLines(
            "ms", m_impl->frameMsHistory.data(), static_cast<int>(m_impl->frameMsHistory.size()),
            static_cast<int>(m_impl->historyOffset), nullptr, 0.0f, 33.3f, ImVec2(0, 42));

        ImGui::Separator();
        ImGui::Text("Objects: %u vis / %u total (%u culled)", stats.visibleObjects,
                    stats.totalObjects, stats.culledObjects);
        ImGui::Text("Draws: %u | Instances: %u | Tris: %llu", stats.totalDrawCalls,
                    stats.totalInstancesDrawn,
                    static_cast<unsigned long long>(stats.totalTriangles));
        ImGui::Text("LODs [0..3]: %u / %u / %u / %u", stats.lodObjectCounts[0],
                    stats.lodObjectCounts[1], stats.lodObjectCounts[2], stats.lodObjectCounts[3]);
        ImGui::Text("Lights: %u clustered (%u shadowed)", stats.activeLocalLights,
                    stats.shadowedLocalLights);
        ImGui::Text("CPU Cull/Batch: %.2f ms | FG Record: %.2f ms", stats.cpuCullAndBatchMs,
                    stats.cpuFrameGraphRecordMs);
        ImGui::Text("RHI Cache Hits: pipe=%llu res=%llu state=%llu",
                    static_cast<unsigned long long>(stats.rhiCacheStats.pipelineCacheHits),
                    static_cast<unsigned long long>(stats.rhiCacheStats.resourceCacheHits),
                    static_cast<unsigned long long>(stats.rhiCacheStats.stateCacheHits));

        if (ImGui::CollapsingHeader("FrameGraph Pass Timers", ImGuiTreeNodeFlags_DefaultOpen)) {
            for (const PassTiming& pt : stats.passTimings) {
                if (pt.culled) {
                    ImGui::TextDisabled("%-20s [culled]", pt.name.c_str());
                } else {
                    ImGui::Text("%-20s GPU %5.2f ms | CPU %5.2f ms", pt.name.c_str(),
                                pt.gpuMilliseconds, pt.cpuMilliseconds);
                }
            }
        }

        if (ImGui::CollapsingHeader("Pipeline Controls", ImGuiTreeNodeFlags_DefaultOpen)) {
            int msaaIdx = (config.msaaSamples >= 4) ? 2 : (config.msaaSamples == 2 ? 1 : 0);
            const char* msaaNames[] = {"1x (Off)", "2x MSAA", "4x MSAA"};
            if (ImGui::Combo("MSAA", &msaaIdx, msaaNames, 3)) {
                config.msaaSamples = (msaaIdx == 2) ? 4u : (msaaIdx == 1 ? 2u : 1u);
            }

            int aaIdx = static_cast<int>(config.post.antiAliasing);
            const char* aaNames[] = {"None", "SMAA", "TAA (Halton)"};
            if (ImGui::Combo("Post AA", &aaIdx, aaNames, 3)) {
                config.post.antiAliasing = static_cast<AntiAliasingMode>(aaIdx);
            }

            int tmIdx = static_cast<int>(config.post.toneMapper);
            const char* tmNames[] = {"ACES Filmic", "AgX", "Reinhard"};
            if (ImGui::Combo("ToneMap", &tmIdx, tmNames, 3)) {
                config.post.toneMapper = static_cast<ToneMapOperator>(tmIdx);
            }

            ImGui::SliderFloat("Exposure (EV)", &config.post.exposureEv100, -4.0f, 4.0f);
            ImGui::Checkbox("SSAO", &config.post.enableSsao);
            ImGui::SameLine();
            ImGui::Checkbox("Bloom", &config.post.enableBloom);
            ImGui::SameLine();
            ImGui::Checkbox("Fog", &config.post.enableFog);
            if (config.post.enableBloom) {
                ImGui::SliderFloat("Bloom Intensity", &config.post.bloomIntensity, 0.0f, 0.35f);
            }
            if (config.post.enableFog) {
                ImGui::SliderFloat("Fog Density", &config.post.fogDensity, 0.0f, 0.05f, "%.4f");
            }

            if (outRequestShaderReload != nullptr && ImGui::Button("Hot-Reload Shaders")) {
                *outRequestShaderReload = true;
            }
            if (outRequestScreenshot != nullptr) {
                ImGui::SameLine();
                if (ImGui::Button("Capture Screenshot")) {
                    *outRequestScreenshot = true;
                }
            }
        }
    }
    ImGui::End();
}

void ImGuiLayer::endFrameAndRender(rhi::ICommandList& cmd, rhi::IFramebuffer* targetFramebuffer,
                                   std::uint32_t framebufferWidth, std::uint32_t framebufferHeight)
{
    ImGui::SetCurrentContext(m_impl->context);
    ImGui::Render();
    const ImDrawData* drawData = ImGui::GetDrawData();
    if (drawData == nullptr || drawData->TotalVtxCount <= 0 || framebufferWidth == 0 ||
        framebufferHeight == 0) {
        return;
    }

    const rhi::ScopedDebugGroup debugScope(cmd, "ImGuiLayer");

    rhi::RenderPassClearDesc rp;
    rp.framebuffer = targetFramebuffer;
    rp.width = framebufferWidth;
    rp.height = framebufferHeight;
    rp.colorLoadOp = rhi::LoadOp::Load;
    rp.depthLoadOp = rhi::LoadOp::DontCare;
    rp.srgbFramebuffer = false;
    cmd.beginRenderPass(rp);

    const float L = drawData->DisplayPos.x;
    const float R = drawData->DisplayPos.x + drawData->DisplaySize.x;
    const float T = drawData->DisplayPos.y;
    const float B = drawData->DisplayPos.y + drawData->DisplaySize.y;
    const glm::mat4 ortho = glm::ortho(L, R, B, T, -1.0f, 1.0f);

    if (drawData->Textures != nullptr) {
        for (ImTextureData* tex : *drawData->Textures) {
            if (tex->Status != ImTextureStatus_OK) {
                m_impl->updateImTexture(tex);
            }
        }
    }

    cmd.bindPipeline(m_impl->pipeline.get());
    cmd.setUniformMat4(m_impl->locProjMatrix, ortho);

    const ImVec2 clipOff = drawData->DisplayPos;
    const float scaleX =
        static_cast<float>(framebufferWidth) / std::max(1.0f, drawData->DisplaySize.x);
    const float scaleY =
        static_cast<float>(framebufferHeight) / std::max(1.0f, drawData->DisplaySize.y);

    const rhi::IndexType idxType =
        (sizeof(ImDrawIdx) == 2) ? rhi::IndexType::UInt16 : rhi::IndexType::UInt32;

    for (const ImDrawList* cmdList : drawData->CmdLists) {
        const std::size_t vbBytes =
            static_cast<std::size_t>(cmdList->VtxBuffer.Size) * sizeof(ImDrawVert);
        const std::size_t ibBytes =
            static_cast<std::size_t>(cmdList->IdxBuffer.Size) * sizeof(ImDrawIdx);
        m_impl->ensureBuffers(vbBytes, ibBytes);

        m_impl->vertexBuffer->upload(0, vbBytes, cmdList->VtxBuffer.Data);
        m_impl->indexBuffer->upload(0, ibBytes, cmdList->IdxBuffer.Data);

        cmd.bindVertexBuffer(0, m_impl->vertexBuffer.get(), 0, sizeof(ImDrawVert));
        cmd.bindIndexBuffer(m_impl->indexBuffer.get(), idxType);

        for (int cmdIdx = 0; cmdIdx < cmdList->CmdBuffer.Size; ++cmdIdx) {
            const ImDrawCmd& pcmd = cmdList->CmdBuffer[cmdIdx];
            const float x1 = (pcmd.ClipRect.x - clipOff.x) * scaleX;
            const float y1 = (pcmd.ClipRect.y - clipOff.y) * scaleY;
            const float x2 = (pcmd.ClipRect.z - clipOff.x) * scaleX;
            const float y2 = (pcmd.ClipRect.w - clipOff.y) * scaleY;
            if (x2 <= x1 || y2 <= y1) {
                continue;
            }

            rhi::ScissorRect scissor;
            scissor.x = static_cast<std::int32_t>(std::max(0.0f, x1));
            scissor.y = static_cast<std::int32_t>(
                std::max(0.0f, static_cast<float>(framebufferHeight) - y2));
            scissor.width = static_cast<std::uint32_t>(x2 - x1);
            scissor.height = static_cast<std::uint32_t>(y2 - y1);
            cmd.setScissor(scissor);

            const auto texId = static_cast<std::uint32_t>(pcmd.GetTexID());
            if (const auto tIt = m_impl->texByNativeHandle.find(texId);
                tIt != m_impl->texByNativeHandle.end()) {
                cmd.bindTexture(0, tIt->second, m_impl->fontSampler.get());
            }

            cmd.drawIndexed(pcmd.ElemCount, 1,
                            static_cast<std::size_t>(pcmd.IdxOffset) * sizeof(ImDrawIdx),
                            static_cast<std::int32_t>(pcmd.VtxOffset), 0);
        }
    }

    cmd.endRenderPass();
}

} // namespace ge::render
