// engine/include/render/material.h
// M3-03 PBR Metallic-Roughness Material model, default fallback textures, and
// std140 UBO layout (zero per-draw uniform string lookups).
#pragma once

#include "rhi/rhi_device.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <string>

namespace ge::render
{

enum class AlphaMode : std::uint8_t { Opaque = 0, Mask = 1, Blend = 2 };

// Exact std140 layout bound to UBO slot 1 (`MaterialBlock`) during Forward+ draws.
struct alignas(16) MaterialUniformBlock {
    glm::vec4 baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};
    glm::vec4 emissiveAndNormalScale{0.0f, 0.0f, 0.0f, 1.0f}; // xyz = emissive, w = normalScale
    glm::vec4 pbrParams{0.0f, 0.5f, 1.0f, 0.5f}; // x=metallic, y=roughness, z=aoStrength, w=cutoff
    glm::ivec4 flags{0, 0, 1, 0}; // x=alphaMode, y=bc5Normal, z=useNormalMap, w=unlit
    bool operator==(const MaterialUniformBlock&) const = default;
};

// Shared 1x1 fallback textures & standard PBR samplers created once per RHI device.
struct DefaultMaterialResources {
    std::shared_ptr<rhi::ITexture> whiteSrgb;
    std::shared_ptr<rhi::ITexture> whiteLinear;
    std::shared_ptr<rhi::ITexture> blackSrgb;
    std::shared_ptr<rhi::ITexture> flatNormalLinear; // (128, 128, 255, 255)
    std::shared_ptr<rhi::ISampler> linearRepeatAniso;
    std::shared_ptr<rhi::ISampler> linearClamp;
    std::shared_ptr<rhi::ISampler> nearestClamp;

    static DefaultMaterialResources create(rhi::IDevice& device);
};

class Material
{
public:
    explicit Material(std::string name = "DefaultPBR");

    const std::string& name() const noexcept
    {
        return m_name;
    }
    std::uint64_t materialId() const noexcept
    {
        return m_materialId;
    }

    // Scalar PBR properties
    glm::vec4 baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};
    float metallicFactor = 0.0f;
    float roughnessFactor = 0.5f;
    float normalScale = 1.0f;
    float occlusionStrength = 1.0f;
    glm::vec3 emissiveFactor{0.0f, 0.0f, 0.0f};
    AlphaMode alphaMode = AlphaMode::Opaque;
    float alphaCutoff = 0.5f;
    bool doubleSided = false;
    bool unlit = false;

    // Texture slots (null uses DefaultMaterialResources fallback)
    //  - baseColorTexture & emissiveTexture MUST use sRGB formats (SRGB8_ALPHA8 / BC7_SRGB)
    //  - metallicRoughness, normal, occlusion MUST use Linear formats (RGBA8_UNORM / BC7_UNORM /
    //  BC5_UNORM)
    std::shared_ptr<rhi::ITexture> baseColorTexture;
    std::shared_ptr<rhi::ITexture> metallicRoughnessTexture;
    std::shared_ptr<rhi::ITexture> normalTexture;
    std::shared_ptr<rhi::ITexture> occlusionTexture;
    std::shared_ptr<rhi::ITexture> emissiveTexture;

    MaterialUniformBlock buildUniformBlock() const noexcept;

    // Binds UBO slot `uboSlot` and the 5 PBR textures (units `firstTexUnit..firstTexUnit+4`).
    void bind(rhi::IDevice& device, rhi::ICommandList& cmd,
              const DefaultMaterialResources& defaults, std::uint32_t uboSlot = 1,
              std::uint32_t firstTexUnit = 0);

private:
    std::uint64_t m_materialId = 0;
    std::string m_name;
    std::shared_ptr<rhi::IBuffer> m_ubo;
    MaterialUniformBlock m_cachedBlock{};
    bool m_uboValid = false;
};

} // namespace ge::render
