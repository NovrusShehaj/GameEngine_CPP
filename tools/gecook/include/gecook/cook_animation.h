// tools/gecook/include/gecook/cook_animation.h
// R5-01: cook a glTF's skins and animations into cooked skeleton/clip payloads.
//
// This is the tools-side half of the cooked animation format: it reads the
// source format (glTF, through fastgltf) and writes the engine's versioned
// binaries, so the shipped runtime never parses a glTF (D-12).
#pragma once

#include "assets/asset_guid.h"
#include "assets/asset_meta.h"
#include "assets/cooked_formats.h"

#include <fastgltf/parser.hpp>
#include <fastgltf/types.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace ge::cook
{

// The glTF extensions the cooker accepts. Shared by every parse of a source
// model, so a second parse can never reject a file the first one accepted: an
// unenabled extension is a hard parse error in fastgltf, not a warning.
inline constexpr auto kGltfSceneExtensions = fastgltf::Extensions::KHR_lights_punctual |
                                             fastgltf::Extensions::KHR_materials_unlit |
                                             fastgltf::Extensions::KHR_texture_basisu;

// One cooked animation asset produced alongside a scene.
struct CookedAnimationAsset {
    assets::AssetType type = assets::AssetType::Unknown; // Skeleton or Clip
    assets::AssetGuid guid{};
    // Logical path recorded in the cook cache. Sub-assets live under the scene's
    // path with a `#` fragment, matching how embedded textures and materials are
    // named.
    std::string logicalPath;
    std::vector<std::uint8_t> bytes;
};

// Cooks every skin and animation in `sourcePath` (a .gltf or .glb).
//
// Emits one Skeleton per glTF skin and one Clip per (animation, skin) pair. A
// model with no skins produces no assets and returns true. Malformed input (a
// non-tree joint hierarchy, more than one unparented joint, a sampler whose key
// times do not increase, a non-decomposable node transform) is an error; things
// M5-04 does not model (morph-target weight channels, a skin with no joints, an
// animation too long to resample within ozz's timepoint limit) are reported
// through `outWarnings`.
//
// Output is deterministic *for a given scene*, and independent of where the
// source tree is checked out: asset GUIDs and logical paths derive from
// `sceneLogicalPath` (the project-relative path) and the scene's `sceneGuid`,
// never from the absolute filesystem path.
bool cookGltfAnimations(const std::filesystem::path& sourcePath, const assets::AssetGuid& sceneGuid,
                        const std::string& sceneLogicalPath,
                        const assets::AssetImportSettings& settings,
                        std::vector<CookedAnimationAsset>& outAssets, std::string* outError,
                        std::vector<std::string>* outWarnings);

} // namespace ge::cook
