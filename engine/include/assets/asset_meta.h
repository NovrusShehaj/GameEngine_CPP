// engine/include/assets/asset_meta.h
// M4-01 Asset Metadata (.meta sidecar files): stable GUID persistence, asset type
// classification, deterministic import settings, and canonical hashing.
#pragma once

#include "assets/asset_guid.h"
#include "assets/sha256.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ge::assets
{

enum class AssetType : std::uint8_t {
    Unknown = 0,
    Mesh = 1,
    Texture = 2,
    Material = 3,
    Shader = 4,
    Audio = 5,
    Scene = 6,    // cooked glTF/GLB model hierarchy (.gescene)
    Prefab = 7,   // M4-04 prefab document (.prefab -> .geprefab)
    Level = 8,    // M4-04 level document (.level / legacy .scene -> .gelevel)
    Skeleton = 9, // R5-01 cooked skeleton (.geskel)
    Clip = 10,    // R5-01 cooked animation clip (.geclip)
};

inline constexpr AssetType kLastAssetType = AssetType::Clip;

std::string_view assetTypeToString(AssetType type) noexcept;
AssetType assetTypeFromString(std::string_view text) noexcept;
AssetType inferAssetTypeFromPath(const std::filesystem::path& path) noexcept;
std::string_view cookedExtensionForType(AssetType type) noexcept;

struct AssetImportSettings {
    // Mesh settings (M4-02 meshoptimizer)
    bool optimizeMesh = true;
    bool generateLods = true;
    std::uint32_t lodCount = 3;
    float lodTargetError = 0.02f;
    float uniformScale = 1.0f;

    // Texture settings (M4-02 KTX2/BC7/BC5/RGBA8)
    std::string colorSpace = "srgb"; // "srgb", "linear", "normal_map"
    bool compressBC = true;
    bool generateMipmaps = true;

    // Shader settings (M4-02 preprocessed permutations)
    std::string shaderStage = "auto"; // "auto", "vertex", "fragment", "compute", "graphics"
    std::string companionStagePath;
    std::vector<std::string> permutations; // e.g. {"ALPHA_MASK=1"}

    // Audio settings (M4-02 WAV/PCM)
    bool audioStream = false;
    bool audioNormalize = false;
    bool audioLoop = false;

    // Animation settings (R5-01). A glTF scene with skins/animations is cooked
    // into one .geskel per skin plus one .geclip per animation; these control
    // the sampling the clip tracks are baked at and which animation indices to
    // skip.
    // Sample rate the clip tracks are resampled to. 0 keeps the source rate
    // (clamped to `animationMaxSampleRate`).
    float animationSampleRate = 30.0f;
    float animationMaxSampleRate = 120.0f;
    // Names of glTF animations not to cook.
    std::vector<std::string> animationSkip;

    // Extensible deterministic key-value settings
    std::map<std::string, std::string> custom;

    Sha256Digest canonicalHash(AssetType type) const noexcept;
    bool operator==(const AssetImportSettings&) const = default;
};

struct AssetMeta {
    static constexpr std::uint32_t kCurrentMetaVersion = 1;

    std::uint32_t metaVersion = kCurrentMetaVersion;
    AssetGuid guid{};
    AssetType assetType = AssetType::Unknown;
    std::uint32_t importerVersion = 1;
    Sha256Digest sourceSha256{};

    // Explicit dependencies declared in the .meta sidecar (either GUIDs or logical paths)
    std::vector<AssetGuid> dependencyGuids;
    std::vector<std::string> dependencyPaths;

    AssetImportSettings importSettings{};

    // Deterministic, canonical text representation (LF line endings, sorted fields).
    std::string serializeToString() const;

    static bool parseFromString(std::string_view text, AssetMeta& outMeta,
                                std::string* outError = nullptr);

    static bool loadFromFile(const std::filesystem::path& metaPath, AssetMeta& outMeta,
                             std::string* outError = nullptr);

    bool saveToFile(const std::filesystem::path& metaPath, std::string* outError = nullptr) const;

    static std::filesystem::path sidecarPathFor(const std::filesystem::path& assetPath);
};

} // namespace ge::assets
