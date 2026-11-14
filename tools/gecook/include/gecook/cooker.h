// tools/gecook/include/gecook/cooker.h
// M4-02 `gecook` Offline Asset Cooker Library (D-12):
//  - Incremental, content-hashed cooking driven by `ge::assets::AssetDatabase`
//  - Dependency-graph topological build order & cascade invalidation
//  - Bit-exact deterministic binary output for Meshes (meshoptimizer),
//    Textures (KTX2/BC7/BC5/RGBA8/RGBA16F), Materials, Shaders, Audio, and Scenes
#pragma once

#include "assets/asset_database.h"
#include "assets/cooked_formats.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace ge::cook
{

struct CookOptions {
    std::filesystem::path sourceRoot;
    std::filesystem::path outputCacheRoot;
    std::filesystem::path
        outputPakPath;             // Optional `.gepak` archive built from cooked output (M4-03)
    std::string targetAssetFilter; // Empty = all assets; else logical path or GUID string
    bool forceRebuild = false;
    bool writeMissingMetaSidecars = true;
    bool checkOnly = false;  // Do not write; report whether all assets are up to date
    bool verifyOnly = false; // Re-read and validate every cooked binary in outputCacheRoot
    bool verbose = false;
};

struct CookedAssetReport {
    assets::AssetGuid guid{};
    std::string logicalPath;
    assets::AssetType assetType = assets::AssetType::Unknown;
    std::filesystem::path cookedPath;
    assets::Sha256Digest artifactKey{};
    assets::Sha256Digest payloadSha256{};
    std::uint64_t byteSize = 0;
    bool wasUpToDate = false;
    bool restoredFromBlob = false;
    float meshAcmrBefore = 0.0f;
    float meshAcmrAfter = 0.0f;
    std::uint32_t meshLodCount = 0;
};

struct CookSummary {
    bool success = false;
    std::size_t totalAssets = 0;
    std::size_t upToDateAssets = 0;
    std::size_t restoredFromBlobAssets = 0;
    std::size_t cookedAssets = 0;
    std::size_t staleAssets = 0; // Populated in `checkOnly` mode
    std::size_t verifiedAssets = 0;
    std::size_t packedAssets = 0;
    std::vector<CookedAssetReport> reports;
    std::vector<std::string> errors;
};

class AssetCooker
{
public:
    static CookSummary execute(const CookOptions& options);

    // Verifies every entry in `cook_cache.manifest` by reading its cooked binary
    // from disk and running full header, SHA-256, and type-specific deserialization.
    static bool verifyCookCache(const std::filesystem::path& cacheRoot, std::size_t& outVerified,
                                std::vector<std::string>& outErrors);

    // Describes one cooked asset in `cacheRoot` as JSON (M4-06): model scenes,
    // prefabs and levels list their nodes/entities with decoded components,
    // baked collision shapes and nav-mesh input; other types print a summary.
    // `asset` is a logical source path or a GUID.
    static bool describeCooked(const std::filesystem::path& cacheRoot, const std::string& asset,
                               std::string& outJson, std::string* outError);

    // Individual deterministic asset cookers (pure source -> serialized GECK binary)
    static bool cookSingleAsset(const assets::AssetDatabase& db, const assets::AssetRecord& record,
                                std::vector<std::uint8_t>& outCookedBytes,
                                CookedAssetReport* outReport, std::string* outError);
};

} // namespace ge::cook
