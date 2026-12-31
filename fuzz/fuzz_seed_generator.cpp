// fuzz/fuzz_seed_generator.cpp (M4-07)
//
// Writes valid seed inputs for every cooked-format fuzzer, in the input layout
// fuzz_cooked_formats.cpp expects (mode byte + body), plus a pak archive for
// fuzz_pak_archive. Usage:
//   fuzz_seed_generator <fuzz/corpora dir> <tests/fixtures/legacy_v1 dir>
// The output is checked in so a campaign starts from real structure.
#include "assets/asset_database.h"
#include "assets/cooked_formats.h"
#include "assets/pak_archive.h"
#include "assets/sha256.h"
#include "core/Scene.h"
#include "core/Transform.h"
#include "ecs/ECSManager.h"
#include "scene/components.h"
#include "scene/cooked_scene.h"
#include "scene/reflection.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <vector>

using namespace ge;
using namespace ge::assets;

namespace
{

std::filesystem::path g_out;

void writeSeed(const std::string& fuzzer, const std::string& name,
               const std::vector<std::uint8_t>& bytes)
{
    const std::filesystem::path dir = g_out / fuzzer;
    std::filesystem::create_directories(dir);
    std::ofstream f(dir / name, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    std::printf("  %s/%s (%zu bytes)\n", fuzzer.c_str(), name.c_str(), bytes.size());
}

// Payload-mode seed (mode byte + payload after the 68-byte envelope) and a
// file-mode seed (mode byte | 1 + the complete file).
void writeCooked(const std::string& fuzzer, const std::string& name,
                 const std::vector<std::uint8_t>& file, std::uint8_t payloadMode = 0u)
{
    std::vector<std::uint8_t> payload{payloadMode};
    payload.insert(payload.end(), file.begin() + kCookedBinaryHeaderSize, file.end());
    writeSeed(fuzzer, name + "_payload", payload);
    std::vector<std::uint8_t> whole{1u};
    whole.insert(whole.end(), file.begin(), file.end());
    writeSeed(fuzzer, name + "_file", whole);
}

std::vector<std::uint8_t> readFile(const std::filesystem::path& p)
{
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

CookedMeshLod cubeLod()
{
    CookedMeshLod lod;
    const glm::vec3 c[8] = {{-0.5f, -0.5f, -0.5f}, {0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, -0.5f},
                            {-0.5f, 0.5f, -0.5f},  {-0.5f, -0.5f, 0.5f}, {0.5f, -0.5f, 0.5f},
                            {0.5f, 0.5f, 0.5f},    {-0.5f, 0.5f, 0.5f}};
    for (const glm::vec3& p : c) {
        CookedVertex v;
        v.position = p;
        v.normal = glm::normalize(p);
        v.uv0 = glm::vec2(p.x + 0.5f, p.y + 0.5f);
        lod.vertices.push_back(v);
    }
    lod.indices = {0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7, 0, 4, 7, 0, 7, 3,
                   1, 2, 6, 1, 6, 5, 0, 1, 5, 0, 5, 4, 3, 7, 6, 3, 6, 2};
    CookedSubMesh sm;
    sm.indexCount = static_cast<std::uint32_t>(lod.indices.size());
    sm.boundsMin = glm::vec3(-0.5f);
    sm.boundsMax = glm::vec3(0.5f);
    lod.subMeshes.push_back(sm);
    return lod;
}

CookedComponentRecord record(const char* type, const void* component)
{
    return scene::encodeCookedComponent(*scene::defaultComponentRegistry().find(type), component);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <corpora dir> <legacy fixture dir>\n", argv[0]);
        return 2;
    }
    g_out = argv[1];
    const std::filesystem::path legacy = argv[2];
    const AssetGuid g1{0x11ull, 0x22ull};
    const AssetGuid g2{0x33ull, 0x44ull};

    // Mesh
    const CookedMeshData mesh =
        optimizeAndBuildCookedMesh(g1, "cube", cubeLod(), true, true, 3, 0.05f);
    writeCooked("fuzz_cooked_mesh", "cube_lods", mesh.serialize());

    // Texture (RGBA8 with mips, BC7, BC5)
    std::vector<std::uint8_t> px(8u * 8u * 4u);
    for (std::size_t i = 0; i < px.size(); ++i) {
        px[i] = static_cast<std::uint8_t>(i * 37u);
    }
    writeCooked("fuzz_cooked_texture", "rgba8_mips",
                buildCookedTextureFromRgba8(g1, "t", px.data(), 8, 8, 0u, false, true).serialize());
    writeCooked("fuzz_cooked_texture", "bc7_srgb",
                buildCookedTextureFromRgba8(g1, "t", px.data(), 8, 8, 0u, true, true).serialize());
    writeCooked("fuzz_cooked_texture", "bc5_normal",
                buildCookedTextureFromRgba8(g1, "t", px.data(), 8, 8, 2u, true, true).serialize());

    // Material
    CookedMaterialData mat;
    mat.guid = g1;
    mat.baseColorTexGuid = g2;
    mat.normalTexGuid = g2;
    mat.alphaMode = 1;
    writeCooked("fuzz_cooked_material", "pbr_textured", mat.serialize());

    // Shader
    CookedShaderData shd;
    shd.guid = g1;
    shd.name = "s";
    CookedShaderPermutation p0;
    p0.vertexSource = "#version 460 core\nvoid main(){gl_Position=vec4(0);}\n";
    p0.fragmentSource = "#version 460 core\nout vec4 c;\nvoid main(){c=vec4(1);}\n";
    p0.stageHash = Sha256Hasher::hashBytes(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(p0.vertexSource.data()), p0.vertexSource.size()));
    shd.permutations.push_back(p0);
    CookedShaderPermutation p1 = p0;
    p1.permutationKey = "ALPHA_MASK=1;";
    shd.permutations.push_back(p1);
    writeCooked("fuzz_cooked_shader", "two_permutations", shd.serialize());

    // Audio
    CookedAudioData aud;
    aud.guid = g1;
    aud.channels = 2;
    aud.sampleRate = 22050;
    aud.samples.assign(256, 1000);
    aud.durationSeconds = 128.0f / 22050.0f;
    writeCooked("fuzz_cooked_audio", "stereo_pcm16", aud.serialize());

    // Model scene, schema 2 with authoring data
    CookedSceneData scn;
    scn.guid = g1;
    scn.name = "model";
    scn.embeddedMeshes.push_back(mesh);
    scn.embeddedMaterials.push_back(mat);
    scn.embeddedTextures.push_back(
        buildCookedTextureFromRgba8(g2, "t", px.data(), 8, 8, 0u, false, false));
    CookedSceneLight light;
    scn.lights.push_back(light);
    CookedSceneNode root;
    root.name = "Root";
    CookedSceneNode prop;
    prop.name = "Prop";
    prop.parentIndex = 0;
    prop.embeddedMeshIndex = 0;
    prop.embeddedMaterialIndices = {0};
    prop.collisionShapeIndex = 1;
    prop.navArea = 1;
    const SpawnPointComponent spawn{2, "blue"};
    prop.components.push_back(record("SpawnPoint", &spawn));
    CookedSceneNode lamp;
    lamp.name = "Lamp";
    lamp.parentIndex = 0;
    lamp.lightIndex = 0;
    lamp.collisionShapeIndex = 0;
    lamp.editorOnly = true;
    const RotatorComponent rot{};
    lamp.components.push_back(record("Rotator", &rot));
    scn.nodes = {root, prop, lamp};
    CookedCollisionShape box;
    CookedCollisionShape tri;
    tri.kind = 4;
    tri.points = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}};
    tri.indices = {0, 1, 2};
    tri.sourceIndex = 1;
    scn.collisionShapes = {box, tri};
    scn.navSource.vertices = {{0, 0, 0}, {1, 0, 0}, {0, 0, 1}};
    scn.navSource.indices = {0, 2, 1};
    scn.navSource.triangleAreas = {1};
    scn.bakeProvenance = {"ge.default-collision", 1, "ge.default-navsource", 1};
    writeCooked("fuzz_cooked_scene", "schema2_authoring", scn.serialize());

    // R5-01: cooked skeleton and clip payloads. The skeleton is a short chain
    // with a rotation and a non-unit scale so the rest-pose paths are exercised;
    // the clip drives every joint with a quaternion sweep and carries an event
    // track.
    {
        CookedSkeletonData skel;
        skel.guid = g1;
        skel.name = "chain";
        skel.jointNames = {"root", "spine", "head"};
        skel.jointParents = {-1, 0, 1};
        skel.restTranslations = {{0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.5f, 0.0f}};
        skel.restRotations = {glm::quat(1.0f, 0.0f, 0.0f, 0.0f),
                              glm::angleAxis(0.25f, glm::vec3(0.0f, 1.0f, 0.0f)),
                              glm::quat(1.0f, 0.0f, 0.0f, 0.0f)};
        skel.restScales = {glm::vec3(1.0f), glm::vec3(1.0f, 1.2f, 1.0f), glm::vec3(1.0f)};
        skel.jointIdentityHash = skeletonJointIdentityHash(skel);
        writeCooked("fuzz_cooked_skeleton", "three_joint_chain", skel.serialize());

        CookedClipData clip;
        clip.guid = g2;
        clip.skeletonGuid = skel.guid;
        clip.skeletonIdentityHash = skel.jointIdentityHash;
        clip.name = "swing";
        clip.duration = 1.0f;
        clip.sampleRate = 30.0f;
        clip.jointCount = skel.jointCount();
        clip.sampleCount = 31;
        clip.translations.assign(clip.jointCount * clip.sampleCount, glm::vec3(0.0f));
        clip.rotations.assign(clip.jointCount * clip.sampleCount,
                              glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
        clip.scales.assign(clip.jointCount * clip.sampleCount, glm::vec3(1.0f));
        for (std::size_t joint = 0; joint < clip.jointCount; ++joint) {
            for (std::size_t sample = 0; sample < clip.sampleCount; ++sample) {
                const std::size_t index = joint * clip.sampleCount + sample;
                const float t =
                    static_cast<float>(sample) / static_cast<float>(clip.sampleCount - 1);
                clip.translations[index] = skel.restTranslations[joint];
                clip.rotations[index] = glm::angleAxis(t, glm::vec3(0.0f, 0.0f, 1.0f));
                clip.scales[index] = skel.restScales[joint];
            }
        }
        CookedClipEventTrack event;
        event.name = "footstep";
        event.values.assign(clip.sampleCount, 0.0f);
        event.values[5] = 1.0f;
        event.threshold = 0.5f;
        clip.eventTracks.push_back(std::move(event));
        writeCooked("fuzz_cooked_clip", "swing_with_event", clip.serialize());
    }

    // Authentic schema-1 files written by the M4-03 cooker (mode bit 1 = schema 1).
    for (const char* f : {"outpost.schema1.gescene", "tri_lamp.schema1.gescene"}) {
        const auto bytes = readFile(legacy / f);
        if (bytes.size() > kCookedBinaryHeaderSize) {
            writeCooked("fuzz_cooked_scene", std::string("legacy_") + f, bytes, 2u);
        }
    }

    // Prefab and level from a live scene
    {
        ECSManager ecs;
        Scene sceneObj(ecs);
        const Entity a = sceneObj.createEntity("Crate");
        ecs.addComponent<SceneEntityId>(a, SceneEntityId{{1}});
        const Entity b = sceneObj.createEntity("Lid");
        ecs.addComponent<SceneEntityId>(b, SceneEntityId{{2}});
        sceneObj.setParent(b, a);
        sceneObj.transform(b)->setPosition(glm::dvec3(0.0, 0.5, 0.0));
        MeshRendererComponent mr;
        mr.mesh = g1;
        mr.materials = {g2};
        ecs.addComponent<MeshRendererComponent>(b, mr);
        ColliderComponent col;
        col.shape = ColliderShape::TriangleMesh;
        col.bakedShapeIndex = 0;
        ecs.addComponent<ColliderComponent>(b, col);
        ecs.addComponent<LightComponent>(a, LightComponent{});
        std::vector<CookedEntityRecord> table;
        scene::flattenSceneToCookedTable(sceneObj, scene::defaultComponentRegistry(), table);

        CookedPrefabData prefab;
        prefab.guid = g1;
        prefab.name = "Crate";
        prefab.entities = table;
        prefab.dependencies = {g1, g2};
        writeCooked("fuzz_cooked_prefab", "crate", prefab.serialize());

        CookedLevelData level;
        level.guid = g2;
        level.name = "Level";
        level.entities = table;
        level.entities[1].prefabInstance = g1;
        level.dependencies = {g1};
        level.collisionShapes = {tri};
        level.navSource = scn.navSource;
        level.bakeProvenance = scn.bakeProvenance;
        writeCooked("fuzz_cooked_level", "two_entities", level.serialize());

        for (const auto& info : scene::defaultComponentRegistry().types()) {
            const Entity e = sceneObj.createEntity();
            const void* c = info->add(ecs, e);
            std::vector<std::uint8_t> seed;
            std::size_t idx = 0;
            for (; idx < scene::defaultComponentRegistry().types().size(); ++idx) {
                if (scene::defaultComponentRegistry().types()[idx].get() == info.get()) {
                    break;
                }
            }
            seed.push_back(static_cast<std::uint8_t>(idx));
            const auto bytes = scene::encodeComponentBinary(*info, c);
            seed.insert(seed.end(), bytes.begin(), bytes.end());
            writeSeed("fuzz_component_stream", info->name, seed);
        }
    }

    // Cook cache manifest + pak archive written by the real writers
    {
        const std::filesystem::path cache =
            std::filesystem::temp_directory_path() / "ge_fuzz_seed_cache";
        std::filesystem::remove_all(cache);
        CookCache cc(cache);
        std::filesystem::path written;
        const auto meshFile = mesh.serialize();
        const auto texFile =
            buildCookedTextureFromRgba8(g2, "t", px.data(), 8, 8, 0u, false, true).serialize();
        CookedBinaryHeader hdr{};
        std::span<const std::uint8_t> payload{};
        unpackCookedBinaryEnvelope(meshFile, hdr, payload);
        cc.storeCookedArtifact(g1, "meshes/cube.obj", AssetType::Mesh, kCookedMeshSchemaVersion,
                               Sha256Hasher::hashBytes(meshFile), hdr.payloadSha256, meshFile,
                               written);
        unpackCookedBinaryEnvelope(texFile, hdr, payload);
        cc.storeCookedArtifact(g2, "textures/t.png", AssetType::Texture,
                               kCookedTextureSchemaVersion, Sha256Hasher::hashBytes(texFile),
                               hdr.payloadSha256, texFile, written);
        cc.saveManifest();
        auto manifest = readFile(cc.manifestPath());
        manifest.insert(manifest.begin(), 0u);
        writeSeed("fuzz_cook_manifest", "two_entries", manifest);

        const std::filesystem::path pak = cache / "seed.gepak";
        std::size_t packed = 0;
        if (PakArchiveWriter::buildFromCookCache(cache, pak, &packed)) {
            writeSeed("fuzz_pak_archive", "two_entries.gepak", readFile(pak));
        }
        std::filesystem::remove_all(cache);
    }
    return 0;
}
