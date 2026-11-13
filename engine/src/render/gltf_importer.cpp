// engine/src/render/gltf_importer.cpp
// M3-03 glTF 2.0 / GLB importer implementation (fastgltf + stb_image + KTX2 + MikkTSpace).
#include "render/gltf_importer.h"

#include "core/asset_path.h"
#include "core/log.h"
#include "render/ktx_loader.h"

#include <fastgltf/core.hpp>
#include <fastgltf/glm_element_traits.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/types.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <utility>

namespace ge::render
{

std::vector<Entity> GltfSceneAsset::instantiateInto(Scene& scene, const WorldPosition& rootOffset,
                                                    float uniformScale) const
{
    std::vector<Entity> created;
    created.reserve(nodes.size());

    Entity groupRoot{};
    const bool useGroupRoot =
        (glm::length(rootOffset) > 0.0 || std::abs(uniformScale - 1.0f) > 1e-5f);
    if (useGroupRoot) {
        groupRoot = scene.createEntity("GltfRoot");
        if (Transform* rt = scene.transform(groupRoot)) {
            rt->setPosition(rootOffset);
            rt->setScale(glm::vec3(uniformScale));
        }
    }

    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const GltfNodeTemplate& n = nodes[i];
        const Entity ent = scene.createEntity(n.name.empty() ? "GltfNode" : n.name);
        if (Transform* tr = scene.transform(ent)) {
            tr->setPosition(n.translation);
            tr->setRotation(n.rotation);
            tr->setScale(n.scale);
        }

        if (n.meshIndex >= 0 && static_cast<std::size_t>(n.meshIndex) < meshes.size()) {
            RenderableComponent rc;
            rc.mesh = meshes[static_cast<std::size_t>(n.meshIndex)];
            if (static_cast<std::size_t>(n.meshIndex) < meshMaterialBindings.size()) {
                rc.materials = meshMaterialBindings[static_cast<std::size_t>(n.meshIndex)];
            }
            scene.ecs().addComponent<RenderableComponent>(ent, std::move(rc));
        }

        if (n.lightIndex >= 0 && static_cast<std::size_t>(n.lightIndex) < lights.size()) {
            scene.ecs().addComponent<LightComponent>(
                ent, lights[static_cast<std::size_t>(n.lightIndex)]);
        }

        created.push_back(ent);
    }

    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const int parentIdx = nodes[i].parentIndex;
        if (parentIdx >= 0 && static_cast<std::size_t>(parentIdx) < created.size()) {
            scene.setParent(created[i], created[static_cast<std::size_t>(parentIdx)]);
        } else if (useGroupRoot) {
            scene.setParent(created[i], groupRoot);
        }
    }

    if (useGroupRoot) {
        created.insert(created.begin(), groupRoot);
    }

    scene.updateTransforms();
    return created;
}

namespace
{

void decomposeTrsMatrix(const glm::mat4& m, glm::dvec3& outT, glm::quat& outR, glm::vec3& outS)
{
    outT = glm::dvec3(m[3][0], m[3][1], m[3][2]);
    glm::vec3 c0(m[0]);
    glm::vec3 c1(m[1]);
    glm::vec3 c2(m[2]);
    outS.x = glm::length(c0);
    outS.y = glm::length(c1);
    outS.z = glm::length(c2);
    if (glm::determinant(glm::mat3(c0, c1, c2)) < 0.0f) {
        outS.x = -outS.x;
    }
    if (std::abs(outS.x) > 1e-6f) {
        c0 /= outS.x;
    }
    if (std::abs(outS.y) > 1e-6f) {
        c1 /= outS.y;
    }
    if (std::abs(outS.z) > 1e-6f) {
        c2 /= outS.z;
    }
    outR = glm::normalize(glm::quat_cast(glm::mat3(c0, c1, c2)));
}

std::shared_ptr<rhi::ITexture> decodeGltfTexture(rhi::IDevice& device, const fastgltf::Asset& asset,
                                                 const std::filesystem::path& baseDir,
                                                 std::size_t textureIndex,
                                                 TextureColorSpace colorSpace,
                                                 bool forceBlockCompress)
{
    if (textureIndex >= asset.textures.size()) {
        return nullptr;
    }
    const fastgltf::Texture& gltfTex = asset.textures[textureIndex];
    std::optional<std::size_t> imgIdx = gltfTex.imageIndex;
    if (gltfTex.basisuImageIndex.has_value()) {
        imgIdx = gltfTex.basisuImageIndex;
    }
    if (!imgIdx.has_value() || *imgIdx >= asset.images.size()) {
        return nullptr;
    }

    const fastgltf::Image& image = asset.images[*imgIdx];
    const std::string debugName =
        !image.name.empty() ? std::string(image.name) : ("GltfImg_" + std::to_string(*imgIdx));
    const bool srgb = (colorSpace == TextureColorSpace::SrgbColor);

    auto loadBytes = [&](const std::uint8_t* ptr, std::size_t len,
                         fastgltf::MimeType mime) -> std::shared_ptr<rhi::ITexture> {
        const bool isKtx2 =
            (mime == fastgltf::MimeType::KTX2) ||
            (len >= 12 && ptr[0] == 0xAB && ptr[1] == 0x4B && ptr[2] == 0x54 && ptr[3] == 0x58);
        if (isKtx2) {
            return loadKtx2FromMemory(device, ptr, len, colorSpace, debugName);
        }
        if (forceBlockCompress) {
            int w = 0;
            int h = 0;
            int comp = 0;
            stbi_uc* rgba = stbi_load_from_memory(ptr, static_cast<int>(len), &w, &h, &comp, 4);
            if (rgba == nullptr) {
                return nullptr;
            }
            std::shared_ptr<rhi::ITexture> compressed;
            if (colorSpace == TextureColorSpace::LinearNormalMap) {
                compressed = createCompressedBC5NormalTexture(
                    device, rgba, static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h),
                    true, debugName);
            } else {
                compressed = createCompressedBC7Texture(device, rgba, static_cast<std::uint32_t>(w),
                                                        static_cast<std::uint32_t>(h), srgb, true,
                                                        debugName);
            }
            stbi_image_free(rgba);
            return compressed;
        }
        return loadImageTextureFromMemory(device, ptr, len, srgb, true, debugName);
    };

    return std::visit(
        fastgltf::visitor{
            [](auto&) -> std::shared_ptr<rhi::ITexture> { return nullptr; },
            [&](const fastgltf::sources::URI& filePath) -> std::shared_ptr<rhi::ITexture> {
                const std::filesystem::path fullPath = baseDir / filePath.uri->fspath();
                const std::string ext = fullPath.extension().string();
                if (ext == ".ktx2" || ext == ".KTX2" ||
                    filePath.mimeType == fastgltf::MimeType::KTX2) {
                    return loadKtx2FromFile(device, fullPath, colorSpace, debugName);
                }
                if (forceBlockCompress) {
                    int w = 0;
                    int h = 0;
                    int comp = 0;
                    stbi_uc* rgba = stbi_load(fullPath.string().c_str(), &w, &h, &comp, 4);
                    if (rgba == nullptr) {
                        return nullptr;
                    }
                    std::shared_ptr<rhi::ITexture> tex =
                        (colorSpace == TextureColorSpace::LinearNormalMap)
                            ? createCompressedBC5NormalTexture(
                                  device, rgba, static_cast<std::uint32_t>(w),
                                  static_cast<std::uint32_t>(h), true, debugName)
                            : createCompressedBC7Texture(
                                  device, rgba, static_cast<std::uint32_t>(w),
                                  static_cast<std::uint32_t>(h), srgb, true, debugName);
                    stbi_image_free(rgba);
                    return tex;
                }
                return loadImageTextureFromFile(device, fullPath, srgb, true, debugName);
            },
            [&](const fastgltf::sources::Array& vector) -> std::shared_ptr<rhi::ITexture> {
                return loadBytes(reinterpret_cast<const std::uint8_t*>(vector.bytes.data()),
                                 vector.bytes.size(), vector.mimeType);
            },
            [&](const fastgltf::sources::Vector& vector) -> std::shared_ptr<rhi::ITexture> {
                return loadBytes(reinterpret_cast<const std::uint8_t*>(vector.bytes.data()),
                                 vector.bytes.size(), vector.mimeType);
            },
            [&](const fastgltf::sources::ByteView& view) -> std::shared_ptr<rhi::ITexture> {
                return loadBytes(reinterpret_cast<const std::uint8_t*>(view.bytes.data()),
                                 view.bytes.size(), view.mimeType);
            },
            [&](const fastgltf::sources::BufferView& view) -> std::shared_ptr<rhi::ITexture> {
                if (view.bufferViewIndex >= asset.bufferViews.size()) {
                    return nullptr;
                }
                const auto& bv = asset.bufferViews[view.bufferViewIndex];
                if (bv.bufferIndex >= asset.buffers.size()) {
                    return nullptr;
                }
                const auto& buffer = asset.buffers[bv.bufferIndex];
                return std::visit(
                    fastgltf::visitor{
                        [](auto&) -> std::shared_ptr<rhi::ITexture> { return nullptr; },
                        [&](const fastgltf::sources::Array& arr) -> std::shared_ptr<rhi::ITexture> {
                            return loadBytes(
                                reinterpret_cast<const std::uint8_t*>(arr.bytes.data()) +
                                    bv.byteOffset,
                                bv.byteLength, view.mimeType);
                        },
                        [&](const fastgltf::sources::Vector& vec)
                            -> std::shared_ptr<rhi::ITexture> {
                            return loadBytes(
                                reinterpret_cast<const std::uint8_t*>(vec.bytes.data()) +
                                    bv.byteOffset,
                                bv.byteLength, view.mimeType);
                        },
                        [&](const fastgltf::sources::ByteView& bview)
                            -> std::shared_ptr<rhi::ITexture> {
                            return loadBytes(
                                reinterpret_cast<const std::uint8_t*>(bview.bytes.data()) +
                                    bv.byteOffset,
                                bv.byteLength, view.mimeType);
                        },
                    },
                    buffer.data);
            },
        },
        image.data);
}

} // namespace

std::shared_ptr<GltfSceneAsset> GltfImporter::loadFromAsset(rhi::IDevice& device,
                                                            const std::string& assetRelativePath,
                                                            const GltfImportOptions& options,
                                                            std::string* outError)
{
    std::filesystem::path resolved;
    if (!AssetRoot::resolve(assetRelativePath, resolved)) {
        if (outError != nullptr) {
            *outError = "invalid asset path: " + assetRelativePath;
        }
        return nullptr;
    }
    return loadFromFile(device, resolved, options, outError);
}

std::shared_ptr<GltfSceneAsset> GltfImporter::loadFromFile(rhi::IDevice& device,
                                                           const std::filesystem::path& filePath,
                                                           const GltfImportOptions& options,
                                                           std::string* outError)
{
    auto gltfFile = fastgltf::MappedGltfFile::FromPath(filePath);
    if (!bool(gltfFile)) {
        if (outError != nullptr) {
            *outError = "Failed to open glTF file: " + filePath.string() + " (" +
                        std::string(fastgltf::getErrorMessage(gltfFile.error())) + ")";
        }
        return nullptr;
    }

    constexpr auto kExtensions =
        fastgltf::Extensions::KHR_lights_punctual | fastgltf::Extensions::KHR_texture_basisu;
    fastgltf::Parser parser(kExtensions);

    constexpr auto kLoadOpts = fastgltf::Options::LoadExternalBuffers |
                               fastgltf::Options::GenerateMeshIndices |
                               fastgltf::Options::DecomposeNodeMatrices;
    const std::filesystem::path baseDir = filePath.parent_path();

    auto parsed = parser.loadGltf(gltfFile.get(), baseDir, kLoadOpts);
    if (parsed.error() != fastgltf::Error::None) {
        if (outError != nullptr) {
            *outError =
                "fastgltf parse failed: " + std::string(fastgltf::getErrorMessage(parsed.error()));
        }
        return nullptr;
    }

    const fastgltf::Asset& asset = parsed.get();
    auto result = std::make_shared<GltfSceneAsset>();

    // Cache decoded textures keyed by (textureIndex, colorSpace) so Sponza's
    // shared maps are uploaded once with the exact sRGB vs Linear format.
    std::unordered_map<std::uint64_t, std::shared_ptr<rhi::ITexture>> texCache;
    auto getOrLoadTex = [&](std::size_t texIdx, TextureColorSpace space) {
        const std::uint64_t key =
            (static_cast<std::uint64_t>(texIdx) << 4u) | static_cast<std::uint64_t>(space);
        if (const auto it = texCache.find(key); it != texCache.end()) {
            return it->second;
        }
        auto loaded = decodeGltfTexture(device, asset, baseDir, texIdx, space,
                                        options.compressTexturesBC7BC5);
        if (loaded) {
            result->textures.push_back(loaded);
        }
        texCache.emplace(key, loaded);
        return loaded;
    };

    // 1. Materials (PBR metallic-roughness)
    auto defaultMaterial = std::make_shared<Material>("GltfDefaultMaterial");
    result->materials.reserve(asset.materials.size() + 1);
    for (std::size_t mIdx = 0; mIdx < asset.materials.size(); ++mIdx) {
        const fastgltf::Material& gm = asset.materials[mIdx];
        auto mat = std::make_shared<Material>(
            !gm.name.empty() ? std::string(gm.name) : ("GltfMat_" + std::to_string(mIdx)));

        mat->baseColorFactor =
            glm::vec4(gm.pbrData.baseColorFactor[0], gm.pbrData.baseColorFactor[1],
                      gm.pbrData.baseColorFactor[2], gm.pbrData.baseColorFactor[3]);
        mat->metallicFactor = gm.pbrData.metallicFactor;
        mat->roughnessFactor = gm.pbrData.roughnessFactor;
        mat->emissiveFactor =
            glm::vec3(gm.emissiveFactor[0], gm.emissiveFactor[1], gm.emissiveFactor[2]);
        mat->doubleSided = gm.doubleSided;
        mat->alphaCutoff = gm.alphaCutoff;
        mat->unlit = gm.unlit;

        switch (gm.alphaMode) {
        case fastgltf::AlphaMode::Opaque:
            mat->alphaMode = AlphaMode::Opaque;
            break;
        case fastgltf::AlphaMode::Mask:
            mat->alphaMode = AlphaMode::Mask;
            break;
        case fastgltf::AlphaMode::Blend:
            mat->alphaMode = AlphaMode::Blend;
            break;
        }

        if (gm.pbrData.baseColorTexture.has_value()) {
            mat->baseColorTexture = getOrLoadTex(gm.pbrData.baseColorTexture->textureIndex,
                                                 TextureColorSpace::SrgbColor);
        }
        if (gm.pbrData.metallicRoughnessTexture.has_value()) {
            mat->metallicRoughnessTexture = getOrLoadTex(
                gm.pbrData.metallicRoughnessTexture->textureIndex, TextureColorSpace::LinearData);
        }
        if (gm.normalTexture.has_value()) {
            mat->normalScale = gm.normalTexture->scale;
            mat->normalTexture =
                getOrLoadTex(gm.normalTexture->textureIndex, TextureColorSpace::LinearNormalMap);
        }
        if (gm.occlusionTexture.has_value()) {
            mat->occlusionStrength = gm.occlusionTexture->strength;
            mat->occlusionTexture =
                getOrLoadTex(gm.occlusionTexture->textureIndex, TextureColorSpace::LinearData);
        }
        if (gm.emissiveTexture.has_value()) {
            mat->emissiveTexture =
                getOrLoadTex(gm.emissiveTexture->textureIndex, TextureColorSpace::SrgbColor);
        }

        result->materials.push_back(std::move(mat));
    }

    // 2. Meshes & Primitives
    result->meshes.reserve(asset.meshes.size());
    result->meshMaterialBindings.reserve(asset.meshes.size());

    for (std::size_t meshIdx = 0; meshIdx < asset.meshes.size(); ++meshIdx) {
        const fastgltf::Mesh& gm = asset.meshes[meshIdx];
        std::vector<Vertex> allVerts;
        std::vector<std::uint32_t> allIndices;
        std::vector<SubMesh> subMeshes;
        std::vector<std::shared_ptr<Material>> boundMaterials;

        std::vector<const fastgltf::Primitive*> orderedPrims;
        orderedPrims.reserve(gm.primitives.size());
        for (const fastgltf::Primitive& p : gm.primitives) {
            if (p.type == fastgltf::PrimitiveType::Triangles) {
                orderedPrims.push_back(&p);
            }
        }
        std::stable_sort(orderedPrims.begin(), orderedPrims.end(),
                         [](const fastgltf::Primitive* a, const fastgltf::Primitive* b) {
                             return a->materialIndex.value_or(0xFFFFFFFFu) <
                                    b->materialIndex.value_or(0xFFFFFFFFu);
                         });

        for (const fastgltf::Primitive* primPtr : orderedPrims) {
            const fastgltf::Primitive& prim = *primPtr;
            const auto posAttr = prim.findAttribute("POSITION");
            if (posAttr == prim.attributes.end()) {
                continue;
            }

            const fastgltf::Accessor& posAcc = asset.accessors[posAttr->accessorIndex];
            if (posAcc.count == 0) {
                continue;
            }

            std::vector<Vertex> primVerts(posAcc.count);
            AABB primBounds;

            fastgltf::iterateAccessorWithIndex<glm::vec3>(asset, posAcc,
                                                          [&](glm::vec3 p, std::size_t idx) {
                                                              primVerts[idx].position = p;
                                                              primBounds.expand(p);
                                                          });

            bool hasNormals = false;
            if (const auto normAttr = prim.findAttribute("NORMAL");
                normAttr != prim.attributes.end()) {
                hasNormals = true;
                fastgltf::iterateAccessorWithIndex<glm::vec3>(
                    asset, asset.accessors[normAttr->accessorIndex],
                    [&](glm::vec3 n, std::size_t idx) {
                        if (idx < primVerts.size()) {
                            primVerts[idx].normal = n;
                        }
                    });
            }

            if (const auto uvAttr = prim.findAttribute("TEXCOORD_0");
                uvAttr != prim.attributes.end()) {
                fastgltf::iterateAccessorWithIndex<glm::vec2>(
                    asset, asset.accessors[uvAttr->accessorIndex],
                    [&](glm::vec2 uv, std::size_t idx) {
                        if (idx < primVerts.size()) {
                            primVerts[idx].uv0 = uv;
                        }
                    });
            }

            bool hasTangents = false;
            if (const auto tanAttr = prim.findAttribute("TANGENT");
                tanAttr != prim.attributes.end()) {
                hasTangents = true;
                fastgltf::iterateAccessorWithIndex<glm::vec4>(
                    asset, asset.accessors[tanAttr->accessorIndex],
                    [&](glm::vec4 t, std::size_t idx) {
                        if (idx < primVerts.size()) {
                            primVerts[idx].tangent = t;
                        }
                    });
            }

            std::vector<std::uint32_t> primIndices;
            if (prim.indicesAccessor.has_value()) {
                const fastgltf::Accessor& idxAcc = asset.accessors[*prim.indicesAccessor];
                primIndices.resize(idxAcc.count);
                fastgltf::copyFromAccessor<std::uint32_t>(asset, idxAcc, primIndices.data());
            } else {
                primIndices.resize(primVerts.size());
                for (std::size_t k = 0; k < primVerts.size(); ++k) {
                    primIndices[k] = static_cast<std::uint32_t>(k);
                }
            }

            if (!hasNormals) {
                MeshBuilder::computeSmoothNormals(primVerts, primIndices);
            }
            if (!hasTangents) {
                MeshBuilder::computeMikkTSpaceTangents(primVerts, primIndices);
            }

            const auto baseVert = static_cast<std::uint32_t>(allVerts.size());
            const auto firstIdx = static_cast<std::uint32_t>(allIndices.size());

            allVerts.insert(allVerts.end(), primVerts.begin(), primVerts.end());
            allIndices.reserve(allIndices.size() + primIndices.size());
            for (const std::uint32_t idx : primIndices) {
                allIndices.push_back(baseVert + idx);
            }

            std::shared_ptr<Material> subMat = defaultMaterial;
            if (prim.materialIndex.has_value() && *prim.materialIndex < result->materials.size()) {
                subMat = result->materials[*prim.materialIndex];
            }
            if (!boundMaterials.empty() && boundMaterials.back() == subMat && !subMeshes.empty()) {
                SubMesh& prevSm = subMeshes.back();
                prevSm.indexCount += static_cast<std::uint32_t>(primIndices.size());
                prevSm.localBounds.expand(primBounds);
            } else {
                const auto localMatSlot = static_cast<std::uint32_t>(boundMaterials.size());
                boundMaterials.push_back(std::move(subMat));

                SubMesh sm;
                sm.firstIndex = firstIdx;
                sm.indexCount = static_cast<std::uint32_t>(primIndices.size());
                sm.baseVertex = 0;
                sm.materialIndex = localMatSlot;
                sm.localBounds = primBounds;
                subMeshes.push_back(sm);
            }
        }

        if (allVerts.empty() || allIndices.empty()) {
            result->meshes.push_back(nullptr);
            result->meshMaterialBindings.emplace_back();
            continue;
        }

        const std::string mName =
            !gm.name.empty() ? std::string(gm.name) : ("GltfMesh_" + std::to_string(meshIdx));
        auto gpuMesh = std::make_shared<Mesh>(device, allVerts, allIndices, std::move(subMeshes),
                                              mName, options.generateAutoLods);
        result->meshes.push_back(std::move(gpuMesh));
        result->meshMaterialBindings.push_back(std::move(boundMaterials));
    }

    // 3. KHR_lights_punctual
    for (const fastgltf::Light& gl : asset.lights) {
        LightComponent lc;
        lc.color = glm::vec3(gl.color[0], gl.color[1], gl.color[2]);
        lc.intensity = gl.intensity;
        lc.range = gl.range.value_or(20.0f);
        lc.innerConeRadians = gl.innerConeAngle.value_or(glm::radians(20.0f));
        lc.outerConeRadians = gl.outerConeAngle.value_or(glm::radians(35.0f));
        switch (gl.type) {
        case fastgltf::LightType::Directional:
            lc.type = LightType::Directional;
            lc.castsShadows = true;
            break;
        case fastgltf::LightType::Point:
            lc.type = LightType::Point;
            break;
        case fastgltf::LightType::Spot:
            lc.type = LightType::Spot;
            break;
        }
        result->lights.push_back(lc);
    }

    // 4. Scene node hierarchy
    auto appendNodeRecursive = [&](auto& self, std::size_t gltfNodeIdx, int parentTemplateIdx,
                                   const glm::mat4& parentWorld) -> void {
        if (gltfNodeIdx >= asset.nodes.size()) {
            return;
        }
        const fastgltf::Node& gn = asset.nodes[gltfNodeIdx];
        GltfNodeTemplate tpl;
        tpl.name = std::string(gn.name);
        tpl.parentIndex = parentTemplateIdx;

        std::visit(fastgltf::visitor{
                       [&](const fastgltf::TRS& trs) {
                           tpl.translation = glm::dvec3(trs.translation[0], trs.translation[1],
                                                        trs.translation[2]);
                           tpl.rotation = glm::quat(trs.rotation[3], trs.rotation[0],
                                                    trs.rotation[1], trs.rotation[2]);
                           tpl.scale = glm::vec3(trs.scale[0], trs.scale[1], trs.scale[2]);
                       },
                       [&](const fastgltf::math::fmat4x4& mat) {
                           glm::mat4 glmMat(1.0f);
                           std::memcpy(glm::value_ptr(glmMat), mat.data(), sizeof(float) * 16);
                           decomposeTrsMatrix(glmMat, tpl.translation, tpl.rotation, tpl.scale);
                       },
                   },
                   gn.transform);

        if (gn.meshIndex.has_value() && *gn.meshIndex < result->meshes.size() &&
            result->meshes[*gn.meshIndex] != nullptr) {
            tpl.meshIndex = static_cast<int>(*gn.meshIndex);
        }
        if (gn.lightIndex.has_value() && *gn.lightIndex < result->lights.size()) {
            tpl.lightIndex = static_cast<int>(*gn.lightIndex);
        }

        glm::mat4 localMat = glm::translate(glm::mat4(1.0f), glm::vec3(tpl.translation));
        localMat *= glm::mat4_cast(tpl.rotation);
        localMat = glm::scale(localMat, tpl.scale);
        const glm::mat4 worldMat = parentWorld * localMat;

        if (tpl.meshIndex >= 0) {
            const auto& m = result->meshes[static_cast<std::size_t>(tpl.meshIndex)];
            result->sceneBounds.expand(m->localBounds().transformed(worldMat));
        }

        const int myIdx = static_cast<int>(result->nodes.size());
        result->nodes.push_back(std::move(tpl));

        for (const std::size_t childIdx : gn.children) {
            self(self, childIdx, myIdx, worldMat);
        }
    };

    if (!asset.scenes.empty()) {
        const std::size_t sceneIdx = asset.defaultScene.value_or(0);
        for (const std::size_t rootIdx : asset.scenes[sceneIdx].nodeIndices) {
            appendNodeRecursive(appendNodeRecursive, rootIdx, -1, glm::mat4(1.0f));
        }
    } else {
        for (std::size_t i = 0; i < asset.nodes.size(); ++i) {
            appendNodeRecursive(appendNodeRecursive, i, -1, glm::mat4(1.0f));
        }
    }

    GE_LOG_INFO("GltfImporter: loaded "
                << filePath.filename().string() << " (" << result->meshes.size() << " meshes, "
                << result->materials.size() << " materials, " << result->textures.size()
                << " textures, " << result->nodes.size() << " nodes)");
    return result;
}

} // namespace ge::render
