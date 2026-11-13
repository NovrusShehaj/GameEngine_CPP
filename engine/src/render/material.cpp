// engine/src/render/material.cpp
// M3-03 PBR Material implementation.
#include "render/material.h"

#include <atomic>
#include <cstring>
#include <utility>

namespace ge::render
{

namespace
{
std::atomic<std::uint64_t> g_nextMaterialId{1};
} // namespace

DefaultMaterialResources DefaultMaterialResources::create(rhi::IDevice& device)
{
    DefaultMaterialResources out;

    auto make1x1 = [&](rhi::TextureFormat fmt, const std::uint8_t rgba[4], const char* name) {
        rhi::TextureDesc d;
        d.dimension = rhi::TextureDimension::Tex2D;
        d.format = fmt;
        d.width = 1;
        d.height = 1;
        d.mipLevels = 1;
        d.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
        d.debugName = name;
        return device.createTexture(d, rgba, 4);
    };

    const std::uint8_t white[4] = {255, 255, 255, 255};
    const std::uint8_t black[4] = {0, 0, 0, 255};
    const std::uint8_t flatNorm[4] = {128, 128, 255, 255};

    out.whiteSrgb = make1x1(rhi::TextureFormat::SRGB8_ALPHA8, white, "Default:WhiteSRGB");
    out.whiteLinear = make1x1(rhi::TextureFormat::RGBA8_UNORM, white, "Default:WhiteLinear");
    out.blackSrgb = make1x1(rhi::TextureFormat::SRGB8_ALPHA8, black, "Default:BlackSRGB");
    out.flatNormalLinear =
        make1x1(rhi::TextureFormat::RGBA8_UNORM, flatNorm, "Default:FlatNormalLinear");

    rhi::SamplerDesc aniso;
    aniso.minFilter = rhi::FilterMode::Linear;
    aniso.magFilter = rhi::FilterMode::Linear;
    aniso.mipFilter = rhi::FilterMode::Linear;
    aniso.useMipmaps = true;
    aniso.wrapU = rhi::WrapMode::Repeat;
    aniso.wrapV = rhi::WrapMode::Repeat;
    aniso.maxAnisotropy = 4.0f;
    aniso.debugName = "Default:SamplerLinearRepeatAniso";
    out.linearRepeatAniso = device.createSampler(aniso);

    rhi::SamplerDesc clamp;
    clamp.minFilter = rhi::FilterMode::Linear;
    clamp.magFilter = rhi::FilterMode::Linear;
    clamp.mipFilter = rhi::FilterMode::Linear;
    clamp.useMipmaps = true;
    clamp.wrapU = rhi::WrapMode::ClampToEdge;
    clamp.wrapV = rhi::WrapMode::ClampToEdge;
    clamp.wrapW = rhi::WrapMode::ClampToEdge;
    clamp.debugName = "Default:SamplerLinearClamp";
    out.linearClamp = device.createSampler(clamp);

    rhi::SamplerDesc nearest;
    nearest.minFilter = rhi::FilterMode::Nearest;
    nearest.magFilter = rhi::FilterMode::Nearest;
    nearest.useMipmaps = false;
    nearest.wrapU = rhi::WrapMode::ClampToEdge;
    nearest.wrapV = rhi::WrapMode::ClampToEdge;
    nearest.debugName = "Default:SamplerNearestClamp";
    out.nearestClamp = device.createSampler(nearest);

    return out;
}

Material::Material(std::string name)
    : m_materialId(g_nextMaterialId.fetch_add(1, std::memory_order_relaxed)),
      m_name(std::move(name))
{
}

MaterialUniformBlock Material::buildUniformBlock() const noexcept
{
    MaterialUniformBlock b;
    b.baseColorFactor = baseColorFactor;
    b.emissiveAndNormalScale = glm::vec4(emissiveFactor, normalScale);
    b.pbrParams = glm::vec4(metallicFactor, roughnessFactor, occlusionStrength, alphaCutoff);
    const bool isBc5 =
        normalTexture != nullptr && normalTexture->format() == rhi::TextureFormat::BC5_UNORM;
    b.flags = glm::ivec4(static_cast<int>(alphaMode), isBc5 ? 1 : 0, normalTexture ? 1 : 0,
                         unlit ? 1 : 0);
    return b;
}

void Material::bind(rhi::IDevice& device, rhi::ICommandList& cmd,
                    const DefaultMaterialResources& defaults, std::uint32_t uboSlot,
                    std::uint32_t firstTexUnit)
{
    const MaterialUniformBlock block = buildUniformBlock();
    if (!m_ubo) {
        rhi::BufferDesc d;
        d.size = sizeof(MaterialUniformBlock);
        d.usage = rhi::BufferUsage::Uniform;
        d.memoryAccess = rhi::MemoryAccess::CpuToGpuDynamic;
        d.debugName = "MatUBO:" + m_name;
        m_ubo = device.createBuffer(d, &block);
        m_cachedBlock = block;
        m_uboValid = true;
    } else if (!m_uboValid || !(block == m_cachedBlock)) {
        m_ubo->upload(0, sizeof(MaterialUniformBlock), &block);
        m_cachedBlock = block;
        m_uboValid = true;
    }

    cmd.bindUniformBuffer(uboSlot, m_ubo.get(), 0, sizeof(MaterialUniformBlock));

    const rhi::ISampler* samp = defaults.linearRepeatAniso.get();
    cmd.bindTexture(firstTexUnit + 0,
                    baseColorTexture ? baseColorTexture.get() : defaults.whiteSrgb.get(), samp);
    cmd.bindTexture(firstTexUnit + 1,
                    metallicRoughnessTexture ? metallicRoughnessTexture.get()
                                             : defaults.whiteLinear.get(),
                    samp);
    cmd.bindTexture(firstTexUnit + 2,
                    normalTexture ? normalTexture.get() : defaults.flatNormalLinear.get(), samp);
    cmd.bindTexture(firstTexUnit + 3,
                    occlusionTexture ? occlusionTexture.get() : defaults.whiteLinear.get(), samp);
    cmd.bindTexture(firstTexUnit + 4,
                    emissiveTexture ? emissiveTexture.get() : defaults.blackSrgb.get(), samp);
}

} // namespace ge::render
