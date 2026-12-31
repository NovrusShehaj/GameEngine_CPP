// engine/include/assets/cooked_formats.h
// M4-02 Versioned Cooked Binary Formats (D-12):
//  - 68-byte universal header (`GECK` magic, container version, asset type,
//    schema version, 128-bit AssetGuid, payload size, SHA-256 payload digest)
//  - CookedMeshData (.gemesh) with meshoptimizer vertex cache/overdraw/fetch & LODs
//  - CookedTextureData (.getex) with BC7/BC5/RGBA8/RGBA16F mip chains
//  - CookedMaterialData (.gemat) with PBR factors & texture/shader GUID links
//  - CookedShaderData (.geshader) with #include-expanded permutation stages
//  - CookedAudioData (.geaudio) with canonical 16-bit PCM & streaming metadata
//  - CookedSceneData (.gescene) with double-precision hierarchy (D-13) & lights;
//    schema 2 (M4-06) adds per-node components from glTF custom properties,
//    prefab spawns, collider/nav flags, and baked collision/nav-mesh input data
//  - CookedPrefabData (.geprefab) and CookedLevelData (.gelevel) (M4-04): flattened
//    entity tables with reflected component records (prefab instances already
//    expanded and overridden at cook time)
//  - CookedSkeletonData (.geskel) and CookedClipData (.geclip) (R5-01): the
//    runtime half of M5-04. The cooker bakes ozz skeletons/clips offline; these
//    payloads carry the engine's own hierarchy, rest pose, sampled tracks and
//    event tracks, so the shipped runtime builds `ge::animation::Skeleton` and
//    `ge::animation::Clip` without an offline baker (D-12).
#pragma once

#include "assets/asset_guid.h"
#include "assets/asset_meta.h"
#include "assets/sha256.h"
#include "core/Scene.h"
#include "rhi/rhi_device.h"
#include "scene/components.h"

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
#include "render/material.h"
#include "render/mesh.h"
#include "render/model_asset.h"
#include "render/shader_system.h"
#include "render/texture_compression.h"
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
// Scene schema history: 1 = M4-02 (hierarchy, meshes, lights); 2 = M4-06
// (authoring data). Readers accept both; writers produce the current version.
inline constexpr std::uint32_t kCookedSceneSchemaVersion = 2;
inline constexpr std::uint32_t kOldestReadableSceneSchemaVersion = 1;
inline constexpr std::uint32_t kCookedPrefabSchemaVersion = 1;
inline constexpr std::uint32_t kCookedLevelSchemaVersion = 1;
inline constexpr std::uint32_t kCookedSkeletonSchemaVersion = 1;
inline constexpr std::uint32_t kCookedClipSchemaVersion = 1;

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

// WAV decoding lives in the tools-only importers library since M4-07
// (importers/wav_import.h); the runtime only reads cooked .geaudio.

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

// One reflected component, encoded with scene::encodeComponentBinary.
struct CookedComponentRecord {
    std::string type;
    std::uint32_t version = 1;
    std::vector<std::uint8_t> properties;

    bool operator==(const CookedComponentRecord&) const = default;
};

// Collision bake output (M4-06). Shape kinds match ge::ColliderShape. Points
// and indices are in the space of the owning node/entity: a ConvexHull carries
// the welded point cloud a hull builder consumes, a TriangleMesh carries welded
// triangles. Building engine-specific shapes is the M5 physics hook's job.
struct CookedCollisionShape {
    std::uint8_t kind = 0;
    glm::vec3 center{0.0f};
    glm::vec3 halfExtents{0.5f};
    float radius = 0.5f;
    float halfHeight = 0.5f;
    std::vector<glm::vec3> points;
    std::vector<std::uint32_t> indices;
    std::uint32_t layer = 0;
    bool isStatic = true;
    bool isTrigger = false;
    std::int32_t sourceIndex = -1; // node (models) or entity table index (levels)

    bool operator==(const CookedCollisionShape&) const = default;
};

// Navigation bake output (M4-06): Recast-style input geometry (welded triangle
// soup with a per-triangle area id, 0 = not walkable) plus agent settings. The
// M7 nav-mesh hook turns this into tiles; the M4 default hook emits it as-is.
struct CookedNavSource {
    float agentRadius = 0.4f;
    float agentHeight = 1.8f;
    float agentMaxClimb = 0.4f;
    float agentMaxSlopeDegrees = 45.0f;
    float cellSize = 0.2f;
    float cellHeight = 0.1f;
    std::vector<glm::vec3> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<std::uint8_t> triangleAreas;

    bool empty() const noexcept
    {
        return indices.empty();
    }
    bool operator==(const CookedNavSource&) const = default;
};

// Which bake hooks produced a cooked asset's collision/nav data.
struct CookedBakeProvenance {
    std::string collisionHook;
    std::uint32_t collisionHookVersion = 0;
    std::string navHook;
    std::uint32_t navHookVersion = 0;

    bool operator==(const CookedBakeProvenance&) const = default;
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

    // Schema 2 (M4-06): authoring data from glTF node custom properties.
    std::vector<CookedComponentRecord> components;
    AssetGuid prefabGuid{};                // ge_prefab: instance spawned at this node
    std::int32_t collisionShapeIndex = -1; // into CookedSceneData::collisionShapes
    std::uint8_t navArea = 0;              // 0 none, 1 walkable, 2 obstacle
    std::uint32_t navAreaId = 0;
    bool editorOnly = false; // ge_hidden: authoring helper, not rendered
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

    // Schema 2 (M4-06)
    std::vector<CookedCollisionShape> collisionShapes;
    CookedNavSource navSource{};
    CookedBakeProvenance bakeProvenance{};

    // Schema version the data was read from (writers always emit the current one).
    std::uint32_t sourceSchemaVersion = kCookedSceneSchemaVersion;

    std::vector<std::uint8_t> serialize() const;
    static bool deserialize(std::span<const std::uint8_t> fileBytes, CookedSceneData& outData,
                            std::string* outError = nullptr, bool verifyPayloadHash = true);
};

// ===========================================================================
// 7. Cooked Prefab (.geprefab) and Level (.gelevel) entity tables (M4-04)
// ===========================================================================

inline constexpr std::uint32_t kMaxCookedEntities = 1u << 20u;
inline constexpr std::uint32_t kMaxComponentsPerEntity = 64;

struct CookedEntityRecord {
    IdPath path;                                   // document-local SceneEntityId path
    std::int32_t parentIndex = -1;                 // into the same table; parents precede children
    AssetGuid prefabInstance{};                    // set on instance roots
    std::vector<CookedComponentRecord> components; // sorted by type name

    bool operator==(const CookedEntityRecord&) const = default;
};

struct CookedPrefabData {
    AssetGuid guid{};
    std::string name;
    std::vector<CookedEntityRecord> entities; // entity 0 is the root
    std::vector<AssetGuid> dependencies;      // referenced assets (preload hints)

    std::vector<std::uint8_t> serialize() const;
    static bool deserialize(std::span<const std::uint8_t> fileBytes, CookedPrefabData& outData,
                            std::string* outError = nullptr, bool verifyPayloadHash = true);
};

struct CookedLevelData {
    AssetGuid guid{};
    std::string name;
    std::vector<CookedEntityRecord> entities;
    std::vector<AssetGuid> dependencies;
    std::vector<CookedCollisionShape> collisionShapes; // baked from level entities
    CookedNavSource navSource{};
    CookedBakeProvenance bakeProvenance{};

    std::vector<std::uint8_t> serialize() const;
    static bool deserialize(std::span<const std::uint8_t> fileBytes, CookedLevelData& outData,
                            std::string* outError = nullptr, bool verifyPayloadHash = true);
};

// ===========================================================================
// 8. Cooked Skeleton (.geskel) and Clip (.geclip) (R5-01, M5-04)
// ===========================================================================
//
// The payload is the engine's own data (`ge::animation::SkeletonData` and
// `ge::animation::ClipData`), not an ozz archive: the runtime rebuilds the ozz
// objects through `ge::animation::buildSkeletonFromCooked` /
// `buildClipFromCooked`, which are runtime builders and therefore stay on the
// runtime side of the D-12 line.
//
// Storing the engine layout keeps the format readable and fuzzable, keeps the
// versioning ours, and means a change in ozz's archive layout cannot silently
// invalidate every cooked animation.

// Bumped whenever `CookedSkeletonData`'s derived data would change meaning.
// The payload is untrusted input by the time the runtime reads it, so every
// count, index and float is range-checked on decode.
inline constexpr std::uint32_t kMaxSkeletonJoints = 1024; // ozz Skeleton::kMaxJoints
inline constexpr std::uint32_t kMaxClipSamples = 1u << 20u;
inline constexpr std::uint32_t kMaxClipEventTracks = 256;
inline constexpr std::uint32_t kMaxJointNameBytes = 256;

struct CookedSkeletonData {
    AssetGuid guid{};
    std::string name;
    // Joints are stored in depth-first order: a joint's parent index is always
    // lower than its own, and exactly one joint has parent -1.
    std::vector<std::string> jointNames;
    std::vector<std::int16_t> jointParents;
    std::vector<glm::vec3> restTranslations;
    std::vector<glm::quat> restRotations;
    std::vector<glm::vec3> restScales;
    // SHA-256 over the canonical joint identity (names, parents, rest pose) so a
    // clip can prove it was authored against this skeleton and not another one
    // with the same joint count.
    Sha256Digest jointIdentityHash{};

    std::size_t jointCount() const noexcept
    {
        return jointNames.size();
    }

    std::vector<std::uint8_t> serialize() const;
    static bool deserialize(std::span<const std::uint8_t> fileBytes, CookedSkeletonData& outData,
                            std::string* outError = nullptr, bool verifyPayloadHash = true);
};

// The hash a clip records to prove skeleton compatibility. Exposed so the
// cooker and the runtime derive it the same way.
Sha256Digest skeletonJointIdentityHash(const CookedSkeletonData& skeleton);
// Same hash from the runtime data (`ge::animation::SkeletonData` fields), so a
// loader can check a clip against the skeleton it actually built.
Sha256Digest skeletonJointIdentityHash(const std::vector<std::string>& jointNames,
                                       const std::vector<std::int16_t>& jointParents,
                                       const std::vector<glm::vec3>& restTranslations,
                                       const std::vector<glm::quat>& restRotations,
                                       const std::vector<glm::vec3>& restScales);

struct CookedClipEventTrack {
    std::string name;
    std::vector<float> values; // one per sample
    float threshold = 0.5f;

    bool operator==(const CookedClipEventTrack&) const = default;
};

struct CookedClipData {
    AssetGuid guid{};
    // Guid of the skeleton this clip was authored against, and the identity hash
    // it had at cook time. Both must match before the runtime builds the clip.
    AssetGuid skeletonGuid{};
    Sha256Digest skeletonIdentityHash{};
    std::string name;
    float duration = 0.0f;
    float sampleRate = 30.0f;
    std::size_t jointCount = 0;
    std::size_t sampleCount = 0;
    // Per joint, per sample: index == joint * sampleCount + sample.
    std::vector<glm::vec3> translations;
    std::vector<glm::quat> rotations;
    std::vector<glm::vec3> scales;
    std::vector<CookedClipEventTrack> eventTracks;

    // True when every track array matches the declared joint/sample counts.
    bool valid() const noexcept
    {
        const std::size_t expected = jointCount * sampleCount;
        return jointCount > 0 && sampleCount > 0 && sampleRate > 0.0f && duration >= 0.0f &&
               translations.size() == expected && rotations.size() == expected &&
               scales.size() == expected;
    }

    std::vector<std::uint8_t> serialize() const;
    static bool deserialize(std::span<const std::uint8_t> fileBytes, CookedClipData& outData,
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
