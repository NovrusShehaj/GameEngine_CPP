// fuzz/fuzz_cooked_formats.cpp (M4-07)
//
// One libFuzzer harness per cooked-format loader the runtime ships. The same
// source is compiled once per target with GE_FUZZ_TARGET selecting the loader.
//
// Input layout: byte 0 selects the mode, the rest is the body.
//   mode & 1 == 0  "payload": the body is wrapped in a GECK envelope with the
//                  correct size and SHA-256, so mutations reach the format's own
//                  parser instead of dying at the hash check. Bit 1 picks an
//                  alternative schema version where the format has history
//                  (model scenes: schema 1 vs 2).
//   mode & 1 == 1  "file": the body is passed as a complete file, exercising
//                  the envelope parser and hash verification themselves.
//
// After a successful decode the harness does what the runtime does next:
// GPU hydration on the CPU mock device (meshes, textures, materials, shaders,
// models) or ECS instantiation through the reflection registry (prefabs,
// levels, model nodes), so bugs in the consumers of decoded data surface too.
#include "animation/animation_player.h"
#include "animation/skeleton.h"
#include "assets/asset_database.h"
#include "assets/cooked_formats.h"
#include "assets/pak_archive.h"
#include "core/Scene.h"
#include "ecs/ECSManager.h"
#include "rhi/rhi_device.h"
#include "scene/cooked_scene.h"
#include "scene/model_instantiation.h"
#include "scene/reflection.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <vector>

#include <unistd.h>

#ifndef GE_FUZZ_TARGET
#error "define GE_FUZZ_TARGET"
#endif

#define GE_FUZZ_MESH 1
#define GE_FUZZ_TEXTURE 2
#define GE_FUZZ_MATERIAL 3
#define GE_FUZZ_SHADER 4
#define GE_FUZZ_AUDIO 5
#define GE_FUZZ_SCENE 6
#define GE_FUZZ_PREFAB 7
#define GE_FUZZ_LEVEL 8
#define GE_FUZZ_MANIFEST 9
#define GE_FUZZ_COMPONENTS 10
#define GE_FUZZ_SKELETON 11
#define GE_FUZZ_CLIP 12

namespace
{

using namespace ge;
using namespace ge::assets;

[[maybe_unused]] constexpr AssetGuid kGuid{0x1234ull, 0x5678ull};

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
[[maybe_unused]] rhi::IDevice& mockDevice()
{
    static std::unique_ptr<rhi::IDevice> s_device = rhi::createMockDevice();
    return *s_device;
}
#endif

[[maybe_unused]] std::vector<std::uint8_t> wrap(AssetType type, std::uint32_t schema,
                                                std::span<const std::uint8_t> body)
{
    return packCookedBinaryEnvelope(type, schema, kGuid, body);
}

template <typename T>
bool decode(std::uint8_t mode, std::span<const std::uint8_t> body, AssetType type,
            std::uint32_t schema, T& out)
{
    if ((mode & 1u) != 0u) {
        return T::deserialize(body, out);
    }
    const std::vector<std::uint8_t> file = wrap(type, schema, body);
    return T::deserialize(file, out);
}

[[maybe_unused]] void instantiateTable(std::span<const CookedEntityRecord> table)
{
    ECSManager ecs;
    Scene scene(ecs);
    (void)scene::instantiateCookedEntities(table, scene, scene::defaultComponentRegistry());
    scene.updateTransforms();
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    if (size < 1u || size > std::size_t{4} * 1024u * 1024u) {
        return 0;
    }
    const std::uint8_t mode = data[0];
    const std::span<const std::uint8_t> body(data + 1, size - 1);

#if GE_FUZZ_TARGET == GE_FUZZ_MESH
    CookedMeshData mesh;
    if (decode(mode, body, AssetType::Mesh, kCookedMeshSchemaVersion, mesh)) {
        (void)mesh.serialize();
#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
        try {
            (void)createRuntimeMeshFromCooked(mockDevice(), mesh);
        } catch (const std::exception&) {
        }
#endif
    }
#elif GE_FUZZ_TARGET == GE_FUZZ_TEXTURE
    CookedTextureData tex;
    if (decode(mode, body, AssetType::Texture, kCookedTextureSchemaVersion, tex)) {
#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
        try {
            (void)createRuntimeTextureFromCooked(mockDevice(), tex);
        } catch (const std::exception&) {
        }
#endif
    }
#elif GE_FUZZ_TARGET == GE_FUZZ_MATERIAL
    CookedMaterialData mat;
    if (decode(mode, body, AssetType::Material, kCookedMaterialSchemaVersion, mat)) {
#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
        (void)createRuntimeMaterialFromCooked(mat);
#endif
    }
#elif GE_FUZZ_TARGET == GE_FUZZ_SHADER
    CookedShaderData shd;
    if (decode(mode, body, AssetType::Shader, kCookedShaderSchemaVersion, shd)) {
        (void)shd.findPermutation("");
#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
        for (const CookedShaderPermutation& p : shd.permutations) {
            try {
                (void)createRuntimeShaderFromCooked(mockDevice(), shd, p.permutationKey);
            } catch (const std::exception&) {
            }
            break; // one compile per input keeps throughput up
        }
#endif
    }
#elif GE_FUZZ_TARGET == GE_FUZZ_AUDIO
    CookedAudioData aud;
    if (decode(mode, body, AssetType::Audio, kCookedAudioSchemaVersion, aud)) {
        (void)aud.frameCount();
    }
#elif GE_FUZZ_TARGET == GE_FUZZ_SCENE
    const std::uint32_t schema = (mode & 2u) != 0u ? 1u : kCookedSceneSchemaVersion;
    CookedSceneData scn;
    if (decode(mode, body, AssetType::Scene, schema, scn)) {
        ECSManager ecs;
        Scene scene(ecs);
        scene::ModelInstantiateOptions opts;
        opts.includeEditorOnly = (mode & 4u) != 0u;
        (void)scene::instantiateModelNodes(scn, kGuid, scene, scene::defaultComponentRegistry(),
                                           opts);
#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
        try {
            if (auto asset = createRuntimeSceneAssetFromCooked(mockDevice(), scn)) {
                ECSManager ecs2;
                Scene scene2(ecs2);
                (void)asset->instantiateInto(scene2, WorldPosition(0.0), 1.0f,
                                             &scene::defaultComponentRegistry());
            }
        } catch (const std::exception&) {
        }
#endif
    }
#elif GE_FUZZ_TARGET == GE_FUZZ_PREFAB
    CookedPrefabData prefab;
    if (decode(mode, body, AssetType::Prefab, kCookedPrefabSchemaVersion, prefab)) {
        ECSManager ecs;
        Scene scene(ecs);
        (void)scene::instantiateCookedPrefab(prefab, scene, scene::defaultComponentRegistry(), 7u);
    }
#elif GE_FUZZ_TARGET == GE_FUZZ_LEVEL
    CookedLevelData level;
    if (decode(mode, body, AssetType::Level, kCookedLevelSchemaVersion, level)) {
        instantiateTable(level.entities);
    }
#elif GE_FUZZ_TARGET == GE_FUZZ_SKELETON
    // The consumer is the runtime builder, which feeds ozz's archive loader, so
    // the harness does what a game does: decode, convert, build.
    CookedSkeletonData skel;
    if (decode(mode, body, AssetType::Skeleton, kCookedSkeletonSchemaVersion, skel)) {
        animation::SkeletonData runtimeData;
        runtimeData.jointNames = skel.jointNames;
        runtimeData.jointParents = skel.jointParents;
        runtimeData.restPoses.resize(skel.jointCount());
        for (std::size_t i = 0; i < skel.jointCount(); ++i) {
            runtimeData.restPoses[i].translation = skel.restTranslations[i];
            runtimeData.restPoses[i].rotation = skel.restRotations[i];
            runtimeData.restPoses[i].scale = skel.restScales[i];
        }
        (void)animation::buildSkeletonFromCooked(runtimeData);
    }
#elif GE_FUZZ_TARGET == GE_FUZZ_CLIP
    CookedClipData clip;
    if (decode(mode, body, AssetType::Clip, kCookedClipSchemaVersion, clip)) {
        // A clip needs a skeleton to build against, and the harness has no
        // second input, so it checks the payload invariants and the sampler
        // path against a skeleton with the clip's own joint count.
        if (clip.valid()) {
            animation::SkeletonData runtimeData;
            runtimeData.jointNames.reserve(clip.jointCount);
            runtimeData.jointParents.reserve(clip.jointCount);
            runtimeData.restPoses.resize(clip.jointCount);
            for (std::size_t i = 0; i < clip.jointCount; ++i) {
                runtimeData.jointNames.push_back("j" + std::to_string(i));
                runtimeData.jointParents.push_back(i == 0 ? -1 : static_cast<std::int16_t>(i - 1));
            }
            if (auto skeleton = animation::buildSkeletonFromCooked(runtimeData)) {
                animation::ClipData clipData;
                clipData.name = clip.name;
                clipData.duration = clip.duration;
                clipData.sampleRate = clip.sampleRate;
                clipData.jointCount = clip.jointCount;
                clipData.sampleCount = clip.sampleCount;
                clipData.translations = clip.translations;
                clipData.rotations = clip.rotations;
                clipData.scales = clip.scales;
                for (const CookedClipEventTrack& track : clip.eventTracks) {
                    animation::ClipData::EventTrack event;
                    event.name = track.name;
                    event.values = track.values;
                    event.threshold = track.threshold;
                    clipData.eventTracks.push_back(std::move(event));
                }
                if (auto built = animation::buildClipFromCooked(clipData, *skeleton)) {
                    animation::AnimationPlayer player(skeleton);
                    player.play(built);
                    player.update(1.0f / 60.0f);
                    (void)player.jointMatrices();
                }
            }
        }
    }
#elif GE_FUZZ_TARGET == GE_FUZZ_MANIFEST
    // The runtime reads cook_cache.manifest from disk (AssetSystem::setCookCacheRoot
    // and pollHotReload), so the harness goes through the real file path.
    static const std::filesystem::path s_root = [] {
        const auto root = std::filesystem::temp_directory_path() /
                          ("ge_fuzz_manifest_" + std::to_string(::getpid()));
        std::filesystem::create_directories(root);
        return root;
    }();
    {
        std::ofstream f(s_root / "cook_cache.manifest", std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(body.data()),
                static_cast<std::streamsize>(body.size()));
    }
    CookCache cache(s_root);
    if (cache.loadManifest()) {
        for (const auto& [guid, entry] : cache.entries()) {
            (void)cache.findByLogicalPath(entry.logicalPath);
            (void)cache.cookedFilePath(guid, entry.assetType);
        }
    }
    (void)mode;
#elif GE_FUZZ_TARGET == GE_FUZZ_COMPONENTS
    // Reflected component property streams, as stored in prefab/level/model
    // records, decoded onto every built-in component type.
    const auto& types = scene::defaultComponentRegistry().types();
    const auto& info = *types[mode % types.size()];
    ECSManager ecs;
    Scene scene(ecs);
    const Entity e = scene.createEntity();
    void* c = info.add(ecs, e);
    scene::BinaryDecodeStats stats;
    if (scene::decodeComponentBinary(info, body, c, nullptr, &stats)) {
        (void)scene::encodeComponentBinary(info, c);
        (void)scene::componentToJson(info, c);
    }
#else
#error "unknown GE_FUZZ_TARGET"
#endif
    return 0;
}
