// tools/importers/include/importers/gltf_importer.h
// M3-03 glTF 2.0 / GLB importer (fastgltf, stb_image, Basis/KTX2, MikkTSpace) that
// builds a GPU GltfSceneAsset straight from source files. Tools-only since M4-07
// (D-12): the runtime builds GltfSceneAsset from cooked .gescene data instead.
#pragma once

#include "render/model_asset.h"
#include "rhi/rhi_device.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace ge::render
{

class GltfImporter
{
public:
    // Loads a .gltf or .glb file resolved inside AssetRoot.
    static std::shared_ptr<GltfSceneAsset> loadFromAsset(rhi::IDevice& device,
                                                         const std::string& assetRelativePath,
                                                         const GltfImportOptions& options = {},
                                                         std::string* outError = nullptr);

    // Loads a .gltf or .glb file from an explicit filesystem path (used by
    // external test assets such as Khronos Sponza and tools).
    static std::shared_ptr<GltfSceneAsset> loadFromFile(rhi::IDevice& device,
                                                        const std::filesystem::path& filePath,
                                                        const GltfImportOptions& options = {},
                                                        std::string* outError = nullptr);
};

} // namespace ge::render
