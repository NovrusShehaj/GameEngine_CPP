// engine/include/assets/cooked_formats.h
// M4-02 Versioned Cooked Binary Formats (D-12):
//  - 68-byte universal header (`GECK` magic, container version, asset type,
//    schema version, 128-bit AssetGuid, payload size, SHA-256 payload digest)
//  - CookedMeshData (.gemesh) with meshoptimizer vertex cache/overdraw/fetch & LODs
//  - CookedTextureData (.getex) with BC7/BC5/RGBA8/RGBA16F mip chains
//  - CookedMaterialData (.gemat) with PBR factors & texture/shader GUID links
//  - CookedShaderData (.geshader) with #include-expanded permutation stages
//  - CookedAudioData (.geaudio) with canonical 16-bit PCM & streaming metadata
//  - CookedSceneData (.gescene) with double-precision hierarchy (D-13) & lights
#pragma once

#include "assets/asset_guid.h"
#include "assets/asset_meta.h"
#include "assets/sha256.h"
#include "core/Scene.h"
#include "rhi/rhi_device.h"

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
#include "render/gltf_importer.h"
#include "render/ktx_loader.h"
#include "render/material.h"
#include "render/mesh.h"
#include "render/shader_system.h"
#endif

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ge::assets
{
inline constexpr std::size_t kCookedBinaryHeaderSize = 68;
inline constexpr std::uint32_t kCookedBinaryMagic = 0x4B434547u; // "GECK" in little-endian
inline constexpr std::uint16_t kCookedContainerVersion = 1;

inline constexpr std::uint32_t kCookedMeshSchemaVersion = 1;
inline constexpr std::uint32_t kCookedTextureSchemaVersion = 1;
inline constexpr std::uint32_t kCookedMaterialSchemaVersion = 1;
inline constexpr std::uint32_t kCookedShaderSchemaVersion = 1;
inline constexpr std::uint32_t kCookedAudioSchemaVersion = 1;
inline constexpr std::uint32_t kCookedSceneSchemaVersion = 1;

struct CookedBinaryHeader {
    std::uint32_t magic = kCookedBinaryMagic;
    std::uint16_t containerVersion = kCookedContainerVersion;
    AssetType assetType = AssetType::Unknown;
    std::uint8_t flags = 0;
    std::uint32_t schemaVersion = 1;
    AssetGuid guid{};
    std::uint64_t payloadByteSize = 0;
    Sha256Digest payloadSha256{};
};

std::vector<std::uint8_t> packCookedBinaryEnvelope(AssetType type, std::uint32_t schemaVersion,
                                                   const AssetGuid& guid,
                                                   std::span<const std::uint8_t> payload,
                                                   Sha256Digest* outPayloadSha256 = nullptr);

bool unpackCookedBinaryEnvelope(std::span<const std::uint8_t> fileBytes,
                                CookedBinaryHeader& outHeader,
                                std::span<const std::uint8_t>& outPayload,
                                std::string* outError = nullptr, bool verifyPayloadHash = true);

// ===========================================================================
// 1. Cooked Mesh (.gemesh) + meshoptimizer pipeline
// ===========================================================================

struct CookedVertex {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec4 tangent{1.0f, 0.0f, 0.0f, 1.0f};
    glm::vec2 uv0{0.0f};

    bool operator==(const CookedVertex&) const = default;
};

struct CookedSubMesh {
    std::uint32_t firstIndex = 0;
    std::uint32_t indexCount = 0;
    std::int32_t baseVertex = 0;
    std::uint32_t materialIndex = 0;
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};
};

struct CookedMeshLod {
    float maxDistance = 0.0f;
    std::vector<CookedVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<CookedSubMesh> subMeshes;
};

struct CookedMeshStats {
    std::uint32_t rawVertexCount = 0;
    std::uint32_t optimizedVertexCount = 0;
    std::uint32_t lodCount = 0;
    float acmrBefore = 0.0f; // Average Cache Miss Ratio before meshoptimizer
    float acmrAfter = 0.0f;  // Average Cache Miss Ratio after meshoptimizer
};

struct CookedMeshData {
    AssetGuid guid{};
    std::string name;
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};
    float acmrBefore = 0.0f;
    float acmrAfter = 0.0f;
    std::vector<CookedMeshLod> lods;

    std::vector<std::uint8_t> serialize() const;
    static bool deserialize(std::span<const std::uint8_t> fileBytes, CookedMeshData& outData,
                            std::string* outError = nullptr, bool verifyPayloadHash = true);
};

// Runs meshoptimizer (vertex remap, vertex cache, overdraw, vertex fetch, and
// multi-LOD simplification) deterministically on `rawLod0`.
CookedMeshData optimizeAndBuildCookedMesh(const AssetGuid& guid, std::string name,
                                          const CookedMeshLod& rawLod0, bool optimizeMesh,
                                          bool generateLods, std::uint32_t targetLodCount,
                                          float lodTargetError, float uniformScale = 1.0f,
                                          CookedMeshStats* outStats = nullptr);

// ===========================================================================
// 2. Cooked Texture (.getex)
// ===========================================================================

struct CookedTextureMip {
    std::uint32_t width = 1;
    std::uint32_t height = 1;
    std::vector<std::uint8_t> bytes;
};

struct CookedTextureData {
    AssetGuid guid{};
    std::string name;
    rhi::TextureFormat format = rhi::TextureFormat::SRGB8_ALPHA8;
    std::uint8_t colorSpace = 0; // 0=SrgbColor, 1=LinearData, 2=LinearNormalMap
    std::uint32_t baseWidth = 1;
    std::uint32_t baseHeight = 1;
    std::vector<CookedTextureMip> mips;

    std::vector<std::uint8_t> serialize() const;
    static bool deserialize(std::span<const std::uint8_t> fileBytes, CookedTextureData& outData,
                            std::string* outError = nullptr, bool verifyPayloadHash = true);
};

// Builds a cooked texture (with deterministic linear-light mip generation and
// BC7 / BC5 block compression when requested) from raw RGBA8 top-level pixels.
CookedTextureData buildCookedTextureFromRgba8(const AssetGuid& guid, std::string name,
                                              const std::uint8_t* rgbaPixels, std::uint32_t width,
                                              std::uint32_t height, std::uint8_t colorSpace,
                                              bool compressBC, bool generateMipmaps);

// ===========================================================================
// 3. Cooked Material (.gemat)
// ===========================================================================

struct CookedMaterialData {
    AssetGuid guid{};
    std::string name = "DefaultPBR";
    glm::vec4 baseColorFactor{1.0f, 1.0f, 1.0f, 1.0f};
    float metallicFactor = 0.0f;
    float roughnessFactor = 0.5f;
    float normalScale = 1.0f;
    float occlusionStrength = 1.0f;
    glm::vec3 emissiveFactor{0.0f, 0.0f, 0.0f};
    std::uint8_t alphaMode = 0; // 0=Opaque, 1=Mask, 2=Blend
    float alphaCutoff = 0.5f;
    bool doubleSided = false;
    bool unlit = false;

    AssetGuid baseColorTexGuid{};
    AssetGuid metallicRoughnessTexGuid{};
    AssetGuid normalTexGuid{};
    AssetGuid occlusionTexGuid{};
    AssetGuid emissiveTexGuid{};
    AssetGuid shaderGuid{};

    std::string baseColorTexPath;
    std::string metallicRoughnessTexPath;
    std::string normalTexPath;
    std::string occlusionTexPath;
    std::string emissiveTexPath;
    std::string shaderPath;

    std::vector<std::uint8_t> serialize() const;
    static bool deserialize(std::span<const std::uint8_t> fileBytes, CookedMaterialData& outData,
                            std::string* outError = nullptr, bool verifyPayloadHash = true);
};

// ===========================================================================
// 4. Cooked Shader (.geshader)
// ===========================================================================

struct CookedShaderPermutation {
    std::string permutationKey; // Canonical "K=V;..." key (empty for default variant)
    std::string vertexSource;
    std::string fragmentSource;
    std::string computeSource;
    Sha256Digest stageHash{};
};

struct CookedShaderData {
    AssetGuid guid{};
    std::string name;
    bool isCompute = false;
    std::vector<CookedShaderPermutation> permutations;

    const CookedShaderPermutation* findPermutation(std::string_view key = "") const noexcept;

    std::vector<std::uint8_t> serialize() const;
    static bool deserialize(std::span<const std::uint8_t> fileBytes, CookedShaderData& outData,
                            std::string* outError = nullptr, bool verifyPayloadHash = true);
};

// ===========================================================================
// 5. Cooked Audio (.geaudio)
// ===========================================================================

struct CookedAudioData {
    AssetGuid guid{};
    std::string name;
    std::uint32_t sampleRate = 44100;
    std::uint16_t channels = 1;
    std::uint16_t bitsPerSample = 16;
    bool stream = false;
    bool loop = false;
    float durationSeconds = 0.0f;
    float peakAmplitude = 0.0f;
    std::vector<std::int16_t> samples; // Interleaved 16-bit signed PCM

    std::uint64_t frameCount() const noexcept
    {
        return channels > 0 ? static_cast<std::uint64_t>(samples.size() / channels) : 0;
    }

    std::vector<std::uint8_t> serialize() const;
    static bool deserialize(std::span<const std::uint8_t> fileBytes, CookedAudioData& outData,
                            std::string* outError = nullptr, bool verifyPayloadHash = true);
};

// Parses a RIFF/WAVE byte buffer into canonical 16-bit signed PCM, stripping
// non-audio metadata chunks (LIST, INFO, JUNK, fact) for deterministic output.
bool decodeWavToCookedAudio(std::span<const std::uint8_t> wavBytes, const AssetGuid& guid,
                            std::string name, bool stream, bool normalize, bool loop,
                            CookedAudioData& outAudio, std::string* outError = nullptr);

// Encodes a deterministic RIFF/WAVE byte buffer (useful for tests & authoring tools).
std::vector<std::uint8_t> encodePcm16ToWav(std::uint32_t sampleRate, std::uint16_t channels,
                                           std::span<const std::int16_t> pcmSamples,
                                           std::string_view optionalListTag = {});

// ===========================================================================
// 6. Cooked Scene (.gescene)
// ===========================================================================

struct CookedSceneLight {
    std::uint8_t type = 1; // 0=Directional, 1=Point, 2=Spot
    glm::vec3 color{1.0f, 1.0f, 1.0f};
    float intensity = 1.0f;
    float range = 15.0f;
    float innerConeRadians = 0.34906585f;
    float outerConeRadians = 0.61086524f;
    glm::vec3 direction{0.0f, -1.0f, 0.0f};
    bool castsShadows = false;
};

struct CookedSceneNode {
    std::string name;
    std::int32_t parentIndex = -1;
    glm::dvec3 translation{0.0, 0.0, 0.0}; // Double-precision world/local position (D-13)
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 scale{1.0f, 1.0f, 1.0f};
    std::int32_t embeddedMeshIndex = -1;
    AssetGuid externalMeshGuid{};
    std::vector<std::uint32_t> embeddedMaterialIndices;
    std::vector<AssetGuid> externalMaterialGuids;
    std::int32_t lightIndex = -1;
    AssetGuid audioGuid{};
    bool castsShadows = true;
    bool visible = true;
};

struct CookedSceneData {
    AssetGuid guid{};
    std::string name;
    glm::vec3 boundsMin{0.0f};
    glm::vec3 boundsMax{0.0f};

    std::vector<CookedTextureData> embeddedTextures;
    std::vector<CookedMaterialData> embeddedMaterials;
    std::vector<CookedMeshData> embeddedMeshes;
    std::vector<CookedSceneLight> lights;
    std::vector<CookedSceneNode> nodes;

    std::vector<std::uint8_t> serialize() const;
    static bool deserialize(std::span<const std::uint8_t> fileBytes, CookedSceneData& outData,
                            std::string* outError = nullptr, bool verifyPayloadHash = true);
};

// ===========================================================================
// Runtime RHI / Scene Hydration Helpers (non-headless)
// ===========================================================================
#if !defined(GE_HEADLESS) || GE_HEADLESS == 0

using TextureResolveFn = std::function<std::shared_ptr<rhi::ITexture>(
    const AssetGuid& guid, std::string_view path, render::TextureColorSpace colorSpace)>;

std::shared_ptr<render::Mesh> createRuntimeMeshFromCooked(rhi::IDevice& device,
                                                          const CookedMeshData& cooked);

std::shared_ptr<rhi::ITexture> createRuntimeTextureFromCooked(rhi::IDevice& device,
                                                              const CookedTextureData& cooked);

std::shared_ptr<render::Material>
createRuntimeMaterialFromCooked(const CookedMaterialData& cooked,
                                const TextureResolveFn& resolveTexture = {});

std::shared_ptr<render::ShaderVariant>
createRuntimeShaderFromCooked(rhi::IDevice& device, const CookedShaderData& cooked,
                              std::string_view permutationKey = "");

std::shared_ptr<render::GltfSceneAsset>
createRuntimeSceneAssetFromCooked(rhi::IDevice& device, const CookedSceneData& cooked,
                                  const TextureResolveFn& resolveExternalTexture = {});

#endif

} // namespace ge::assets
