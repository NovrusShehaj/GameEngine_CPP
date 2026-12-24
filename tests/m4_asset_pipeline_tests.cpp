// tests/m4_asset_pipeline_tests.cpp
// M4-01 (Asset Database: GUIDs, .meta sidecars, dependency graph, cook cache) &
// M4-02 (`gecook`: versioned binary formats, meshoptimizer, textures, materials,
// shaders, audio, scenes, incremental cooking, bit-exact determinism, CLI).

#include "assets/asset_database.h"
#include "assets/asset_guid.h"
#include "assets/asset_meta.h"
#include "assets/cooked_formats.h"
#include "assets/sha256.h"
#include "gecook/cooker.h"
#include "importers/image_import.h"
#include "importers/wav_import.h"
#include "scene/cooked_scene.h"
#include "scene/reflection.h"
#include "testing_framework.h"

#include "assets/asset_system.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <string>
#include <vector>

#ifdef _WIN32
#include <process.h>
#define GE_M4_PID _getpid()
#else
#include <sys/wait.h>
#include <unistd.h>
#define GE_M4_PID getpid()
#endif

using namespace ge;

namespace
{

struct TempDirScope {
    std::filesystem::path dir;

    explicit TempDirScope(const std::string& tag)
    {
        dir = std::filesystem::temp_directory_path() /
              ("ge_m4_" + tag + "_" + std::to_string(GE_M4_PID));
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
    }

    TempDirScope(const TempDirScope&) = delete;
    TempDirScope& operator=(const TempDirScope&) = delete;
    TempDirScope(TempDirScope&&) = delete;
    TempDirScope& operator=(TempDirScope&&) = delete;

    ~TempDirScope()
    {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void writeTextFile(const std::filesystem::path& p, std::string_view content)
{
    std::error_code ec;
    if (p.has_parent_path()) {
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
}

void writeBinaryFile(const std::filesystem::path& p, std::span<const std::uint8_t> bytes)
{
    std::error_code ec;
    if (p.has_parent_path()) {
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
}

std::vector<std::uint8_t> readBinaryFile(const std::filesystem::path& p)
{
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (!in) {
        return {};
    }
    const auto sz = in.tellg();
    if (sz <= 0) {
        return {};
    }
    in.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(sz));
    in.read(reinterpret_cast<char*>(buf.data()), sz);
    return buf;
}

void writeMinimalTga(const std::filesystem::path& p, std::uint16_t w, std::uint16_t h,
                     std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a = 255)
{
    std::vector<std::uint8_t> bytes(18u + static_cast<std::size_t>(w) * h * 4u, 0u);
    bytes[2] = 2u; // Uncompressed true-color
    bytes[12] = static_cast<std::uint8_t>(w & 0xFFu);
    bytes[13] = static_cast<std::uint8_t>((static_cast<unsigned int>(w) >> 8u) & 0xFFu);
    bytes[14] = static_cast<std::uint8_t>(h & 0xFFu);
    bytes[15] = static_cast<std::uint8_t>((static_cast<unsigned int>(h) >> 8u) & 0xFFu);
    bytes[16] = 32u;
    for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h; ++i) {
        // Vary slightly per pixel so BC7/BC5 blocks exercise non-trivial endpoints
        const auto tweak = static_cast<std::uint8_t>((i * 7u) & 0x1Fu);
        bytes[18u + i * 4u + 0u] = static_cast<std::uint8_t>(b ^ tweak);
        bytes[18u + i * 4u + 1u] = static_cast<std::uint8_t>(g ^ tweak);
        bytes[18u + i * 4u + 2u] = static_cast<std::uint8_t>(r ^ tweak);
        bytes[18u + i * 4u + 3u] = a;
    }
    writeBinaryFile(p, bytes);
}

// Generates an unoptimized UV sphere OBJ with duplicate per-corner vertices and
// scrambled triangle order so meshoptimizer measurably reduces ACMR and vertex count
// and simplifies cleanly into multiple LODs.
std::string generateUnoptimizedSphereObj(std::uint32_t slices, std::uint32_t stacks)
{
    std::string obj = "# Procedural test sphere\no TestSphere\n";
    struct Corner {
        float px, py, pz, u, v;
    };
    std::vector<Corner> corners;
    for (std::uint32_t st = 0; st <= stacks; ++st) {
        const float v = static_cast<float>(st) / static_cast<float>(stacks);
        const float phi = v * std::numbers::pi_v<float>;
        for (std::uint32_t sl = 0; sl <= slices; ++sl) {
            const float u = static_cast<float>(sl) / static_cast<float>(slices);
            const float theta = u * 2.0f * std::numbers::pi_v<float>;
            Corner c{};
            c.px = std::sin(phi) * std::cos(theta);
            c.py = std::cos(phi);
            c.pz = std::sin(phi) * std::sin(theta);
            c.u = u;
            c.v = v;
            corners.push_back(c);
        }
    }

    // Build triangles in strided/scrambled order to create poor pre-cook vertex cache locality
    struct Tri {
        std::uint32_t a, b, c;
        bool secondMat;
    };
    std::vector<Tri> tris;
    const std::uint32_t stride = slices + 1u;
    for (std::uint32_t st = 0; st < stacks; ++st) {
        for (std::uint32_t sl = 0; sl < slices; ++sl) {
            const std::uint32_t i0 = st * stride + sl;
            const std::uint32_t i1 = i0 + 1u;
            const std::uint32_t i2 = (st + 1u) * stride + sl;
            const std::uint32_t i3 = i2 + 1u;
            const bool mat1 = (st >= stacks / 2u);
            if (st != 0u) {
                tris.push_back({i0, i2, i1, mat1});
            }
            if (st + 1u != stacks) {
                tris.push_back({i1, i2, i3, mat1});
            }
        }
    }

    for (const auto& c : corners) {
        char line[128]{};
        std::snprintf(line, sizeof(line), "v %.6f %.6f %.6f\nvt %.6f %.6f\n",
                      static_cast<double>(c.px), static_cast<double>(c.py),
                      static_cast<double>(c.pz), static_cast<double>(c.u),
                      static_cast<double>(c.v));
        obj += line;
    }

    // Emit interleaved triangles (every 13th triangle) to defeat sequential locality before cooking
    obj += "usemtl MatTop\n";
    for (std::size_t step = 0; step < 13u; ++step) {
        for (std::size_t ti = step; ti < tris.size(); ti += 13u) {
            if (!tris[ti].secondMat) {
                char fline[96]{};
                std::snprintf(fline, sizeof(fline), "f %u/%u %u/%u %u/%u\n", tris[ti].a + 1u,
                              tris[ti].a + 1u, tris[ti].b + 1u, tris[ti].b + 1u, tris[ti].c + 1u,
                              tris[ti].c + 1u);
                obj += fline;
            }
        }
    }
    obj += "usemtl MatBottom\n";
    for (std::size_t step = 0; step < 13u; ++step) {
        for (std::size_t ti = step; ti < tris.size(); ti += 13u) {
            if (tris[ti].secondMat) {
                char fline[96]{};
                std::snprintf(fline, sizeof(fline), "f %u/%u %u/%u %u/%u\n", tris[ti].a + 1u,
                              tris[ti].a + 1u, tris[ti].b + 1u, tris[ti].b + 1u, tris[ti].c + 1u,
                              tris[ti].c + 1u);
                obj += fline;
            }
        }
    }
    return obj;
}

int runCliProcess(const std::string& exePath, const std::vector<std::string>& args)
{
#ifdef _WIN32
    std::vector<const char*> argv;
    argv.push_back(exePath.c_str());
    for (const auto& a : args) {
        argv.push_back(a.c_str());
    }
    argv.push_back(nullptr);
    return static_cast<int>(_spawnv(_P_WAIT, exePath.c_str(), argv.data()));
#else
    const pid_t pid = fork();
    if (pid < 0) {
        return -1;
    }
    if (pid == 0) {
        std::vector<char*> argv;
        std::string prog = exePath;
        std::vector<std::string> copyArgs = args;
        argv.push_back(prog.data());
        for (auto& a : copyArgs) {
            argv.push_back(a.data());
        }
        argv.push_back(nullptr);
        execv(prog.c_str(), argv.data());
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) {
        return -1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}

} // namespace

TEST_CASE("M4-01: FIPS 180-4 SHA-256 vectors and hex round-trip")
{
    CHECK(assets::Sha256Hasher::hashString("").toHex() ==
          "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(assets::Sha256Hasher::hashString("abc").toHex() ==
          "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(
        assets::Sha256Hasher::hashString("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")
            .toHex() == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    assets::Sha256Digest parsed{};
    CHECK(assets::Sha256Digest::fromHex(
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", parsed));
    CHECK(parsed.toHex() == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    assets::Sha256Digest bad{};
    CHECK(!assets::Sha256Digest::fromHex("not_a_64_char_hex", bad));
}

TEST_CASE("M4-01: AssetGuid deterministic path derivation, parsing, and stability")
{
    const auto g1 = assets::AssetGuid::fromPathDeterministic("textures/brick_albedo.tga");
    const auto g2 = assets::AssetGuid::fromPathDeterministic("./textures\\brick_albedo.tga");
    const auto g3 = assets::AssetGuid::fromPathDeterministic("textures/stone_albedo.tga");

    CHECK(g1.valid());
    CHECK(g1 == g2);
    CHECK(g1 != g3);

    const std::string text = g1.toString();
    CHECK(text.size() == 36u);
    CHECK(assets::AssetGuid::parse(text) == g1);

    const auto randA = assets::AssetGuid::generateRandom();
    const auto randB = assets::AssetGuid::generateRandom();
    CHECK(randA.valid());
    CHECK(randB.valid());
    CHECK(randA != randB);

    CHECK(!assets::AssetGuid::parse("invalid-guid-string").valid());
    CHECK(!assets::AssetGuid::parse("").valid());
}

TEST_CASE("M4-01: .meta sidecar canonical serialization, round-trip, and validation")
{
    assets::AssetMeta meta{};
    meta.guid = assets::AssetGuid::fromPathDeterministic("shaders/pbr.shader");
    meta.assetType = assets::AssetType::Shader;
    meta.importerVersion = 2;
    meta.sourceSha256 = assets::Sha256Hasher::hashString("shader_body");
    meta.dependencyGuids = {
        assets::AssetGuid::fromPathDeterministic("shaders/b.glsl"),
        assets::AssetGuid::fromPathDeterministic("shaders/a.glsl"),
    };
    meta.importSettings.permutations = {"SKINNED=1", "ALPHA_MASK=1"};
    meta.importSettings.custom["author"] = "engine_test";

    const std::string serialized1 = meta.serializeToString();
    assets::AssetMeta loaded{};
    std::string err;
    CHECK(assets::AssetMeta::parseFromString(serialized1, loaded, &err));
    CHECK(err.empty());
    CHECK(loaded.guid == meta.guid);
    CHECK(loaded.assetType == assets::AssetType::Shader);
    CHECK(loaded.importerVersion == 2u);
    CHECK(loaded.sourceSha256 == meta.sourceSha256);
    CHECK(loaded.importSettings.permutations ==
          (std::vector<std::string>{"ALPHA_MASK=1", "SKINNED=1"}));
    CHECK(loaded.importSettings.canonicalHash(assets::AssetType::Shader) ==
          meta.importSettings.canonicalHash(assets::AssetType::Shader));
    // Re-serializing produces byte-identical canonical text
    CHECK(loaded.serializeToString() == serialized1);

    assets::AssetMeta rejected{};
    CHECK(!assets::AssetMeta::parseFromString("meta_version = 999\nguid = " + meta.guid.toString(),
                                              rejected, &err));
    CHECK(!assets::AssetMeta::parseFromString("meta_version = 1\nguid = broken", rejected, &err));
}

TEST_CASE(
    "M4-01: AssetDatabase preserves GUID across asset rename/move and rejects duplicate GUIDs")
{
    TempDirScope tmp("db_guid_move");
    const auto srcDir = tmp.dir / "assets";
    writeMinimalTga(srcDir / "textures/wood.tga", 8, 8, 180, 120, 60);

    assets::AssetDatabase db1(srcDir);
    std::string err;
    CHECK(db1.scan(true, &err));
    const auto* rec1 = db1.findByPath("textures/wood.tga");
    REQUIRE(rec1 != nullptr);
    if (rec1 == nullptr) {
        return;
    }
    const assets::AssetGuid originalGuid = rec1->guid;
    CHECK(std::filesystem::exists(srcDir / "textures/wood.tga.meta"));

    // Move both source asset and its `.meta` sidecar to a new subfolder & filename
    std::filesystem::create_directories(srcDir / "props/bark");
    std::filesystem::rename(srcDir / "textures/wood.tga", srcDir / "props/bark/oak_bark.tga");
    std::filesystem::rename(srcDir / "textures/wood.tga.meta",
                            srcDir / "props/bark/oak_bark.tga.meta");

    assets::AssetDatabase db2(srcDir);
    CHECK(db2.scan(true, &err));
    CHECK(db2.findByPath("textures/wood.tga") == nullptr);
    const auto* moved = db2.findByGuid(originalGuid);
    REQUIRE(moved != nullptr);
    if (moved == nullptr) {
        return;
    }
    CHECK(moved->logicalPath == "props/bark/oak_bark.tga");

    // Duplicate GUID collision must fail deterministically
    writeMinimalTga(srcDir / "props/duplicate.tga", 4, 4, 255, 0, 0);
    std::filesystem::copy_file(srcDir / "props/bark/oak_bark.tga.meta",
                               srcDir / "props/duplicate.tga.meta",
                               std::filesystem::copy_options::overwrite_existing);
    assets::AssetDatabase dbCollision(srcDir);
    std::string collisionErr;
    CHECK(!dbCollision.scan(false, &collisionErr));
    CHECK(collisionErr.find("Duplicate AssetGuid") != std::string::npos);
}

TEST_CASE(
    "M4-01: AssetDependencyGraph topological ordering, invalidation cascade, and cycle detection")
{
    assets::AssetDependencyGraph graph;
    const auto gCommon = assets::AssetGuid::fromPathDeterministic("shaders/common.glsl");
    const auto gShader = assets::AssetGuid::fromPathDeterministic("shaders/lit.shader");
    const auto gTex = assets::AssetGuid::fromPathDeterministic("textures/albedo.tga");
    const auto gMat = assets::AssetGuid::fromPathDeterministic("materials/hero.mat");
    const auto gScene = assets::AssetGuid::fromPathDeterministic("scenes/arena.scene");

    graph.addDependency(gShader, gCommon);
    graph.addDependency(gMat, gShader);
    graph.addDependency(gMat, gTex);
    graph.addDependency(gScene, gMat);

    CHECK(!graph.hasCycle());

    std::vector<assets::AssetGuid> topo;
    CHECK(graph.topologicalCookOrder(topo));
    CHECK(topo.size() == 5u);

    auto indexOf = [&](const assets::AssetGuid& g) -> std::size_t {
        for (std::size_t i = 0; i < topo.size(); ++i) {
            if (topo[i] == g) {
                return i;
            }
        }
        return 999u;
    };
    CHECK(indexOf(gCommon) < indexOf(gShader));
    CHECK(indexOf(gShader) < indexOf(gMat));
    CHECK(indexOf(gTex) < indexOf(gMat));
    CHECK(indexOf(gMat) < indexOf(gScene));

    // Editing `common.glsl` invalidates common -> lit.shader -> hero.mat -> arena.scene, NOT
    // albedo.tga
    const auto invalidated = graph.invalidationSet(gCommon);
    CHECK(invalidated.size() == 4u);
    CHECK(invalidated[0] == gCommon);
    CHECK(invalidated[1] == gShader);
    CHECK(invalidated[2] == gMat);
    CHECK(invalidated[3] == gScene);

    // Introduce a cycle: common.glsl -> arena.scene
    graph.addDependency(gCommon, gScene);
    std::vector<assets::AssetGuid> cyclePath;
    CHECK(graph.hasCycle(&cyclePath));
    CHECK(cyclePath.size() >= 4u);
    std::string cycleErr;
    CHECK(!graph.topologicalCookOrder(topo, &cycleErr));
    CHECK(!cycleErr.empty());
}

TEST_CASE(
    "M4-02: gecook cooks all 6 asset types deterministically with incremental & cascade cache")
{
    TempDirScope tmp("gecook_full");
    const auto srcDir = tmp.dir / "src_assets";
    const auto cacheDirA = tmp.dir / "cook_cache_a";
    const auto cacheDirB = tmp.dir / "cook_cache_b";

    // 1. Mesh (.obj -> .gemesh with meshoptimizer vertex cache + 3 LODs)
    writeTextFile(srcDir / "meshes/sphere.obj", generateUnoptimizedSphereObj(28, 20));

    // 2. Textures (.tga albedo -> BC7_SRGB, _normal.tga -> BC5_UNORM)
    writeMinimalTga(srcDir / "textures/hero_albedo.tga", 16, 16, 210, 80, 45);
    writeMinimalTga(srcDir / "textures/hero_normal.tga", 16, 16, 128, 128, 255);

    // 3. Shaders (#include library + vertex + fragment + .shader manifest with permutations)
    writeTextFile(srcDir / "shaders/common_math.glsl",
                  "vec3 applyTint(vec3 c, float factor) { return c * factor; }\n");
    writeTextFile(srcDir / "shaders/hero.vert", "#version 460 core\n"
                                                "layout(location = 0) in vec3 aPos;\n"
                                                "layout(location = 3) in vec2 aUV;\n"
                                                "layout(location = 0) out vec2 vUV;\n"
                                                "void main() {\n"
                                                "    vUV = aUV;\n"
                                                "    gl_Position = vec4(aPos, 1.0);\n"
                                                "}\n");
    writeTextFile(srcDir / "shaders/hero.frag",
                  "#version 460 core\n"
                  "#include \"common_math.glsl\"\n"
                  "layout(location = 0) in vec2 vUV;\n"
                  "layout(location = 0) out vec4 FragColor;\n"
                  "void main() {\n"
                  "#ifdef ALPHA_MASK\n"
                  "    if (vUV.x < 0.01) discard;\n"
                  "#endif\n"
                  "    FragColor = vec4(applyTint(vec3(vUV, 0.5), 1.0), 1.0);\n"
                  "}\n");
    writeTextFile(srcDir / "shaders/hero.shader",
                  "vertex = hero.vert\n"
                  "fragment = hero.frag\n"
                  "permutations = ALPHA_MASK=1;ALPHA_MASK=1,SKINNED=1\n");

    // 4. Material (.mat referencing textures and shader)
    writeTextFile(srcDir / "materials/hero.mat",
                  "name = HeroPBR\n"
                  "base_color = 0.9, 0.4, 0.2, 1.0\n"
                  "metallic = 0.25\n"
                  "roughness = 0.35\n"
                  "alpha_mode = mask\n"
                  "alpha_cutoff = 0.4\n"
                  "double_sided = true\n"
                  "base_color_texture = ../textures/hero_albedo.tga\n"
                  "normal_texture = ../textures/hero_normal.tga\n"
                  "shader = ../shaders/hero.shader\n");

    // 5. Audio (.wav with RIFF JUNK metadata chunk)
    std::vector<std::int16_t> toneSamples(std::size_t{4410} * 2u); // 0.1s stereo @ 44.1 kHz
    for (std::size_t f = 0; f < 4410; ++f) {
        const float t = static_cast<float>(f) / 44100.0f;
        const auto s = static_cast<std::int16_t>(
            std::lround(std::sin(2.0f * std::numbers::pi_v<float> * 440.0f * t) * 16000.0f));
        toneSamples[f * 2] = s;
        toneSamples[f * 2 + 1] = static_cast<std::int16_t>(-s);
    }
    const auto wavWithJunkA =
        assets::encodePcm16ToWav(44100, 2, toneSamples, "Exported_2026_11_13_09_00_00");
    writeBinaryFile(srcDir / "audio/ambience.wav", wavWithJunkA);

    // 6. Scene (.scene with double-precision world coordinates D-13, mesh/material/audio refs,
    // light)
    writeTextFile(srcDir / "scenes/outpost.scene",
                  "name = OutpostLevel\n"
                  "[light]\n"
                  "type = directional\n"
                  "color = 1.0, 0.95, 0.85\n"
                  "intensity = 4.5\n"
                  "direction = -0.4, -0.8, -0.3\n"
                  "casts_shadows = true\n"
                  "\n"
                  "[node]\n"
                  "name = SunLight\n"
                  "position = 0.0, 500.0, 0.0\n"
                  "light_index = 0\n"
                  "\n"
                  "[node]\n"
                  "name = DistantBeacon\n"
                  "parent = SunLight\n"
                  "position = 125432.875, -18.25, -98765.125\n"
                  "euler_deg = 0.0, 45.0, 0.0\n"
                  "scale = 2.0, 2.0, 2.0\n"
                  "mesh = ../meshes/sphere.obj\n"
                  "materials = ../materials/hero.mat, ../materials/hero.mat\n"
                  "audio = ../audio/ambience.wav\n");

    // --- Initial full cook into cacheDirA and independent cacheDirB ---
    cook::CookOptions optsA{};
    optsA.sourceRoot = srcDir;
    optsA.outputCacheRoot = cacheDirA;
    const cook::CookSummary sumA = cook::AssetCooker::execute(optsA);
    REQUIRE(sumA.success);
    CHECK(sumA.totalAssets == 10u);
    CHECK(sumA.cookedAssets == 10u);
    CHECK(sumA.upToDateAssets == 0u);

    cook::CookOptions optsB{};
    optsB.sourceRoot = srcDir;
    optsB.outputCacheRoot = cacheDirB;
    const cook::CookSummary sumB = cook::AssetCooker::execute(optsB);
    REQUIRE(sumB.success);
    CHECK(sumB.cookedAssets == 10u);

    // Verify 100% byte-for-byte determinism across every cooked binary between A and B!
    REQUIRE(sumA.reports.size() == sumB.reports.size());
    bool checkedMeshStats = false;
    for (std::size_t i = 0; i < sumA.reports.size(); ++i) {
        CHECK(sumA.reports[i].guid == sumB.reports[i].guid);
        CHECK(sumA.reports[i].payloadSha256 == sumB.reports[i].payloadSha256);
        const auto bytesA = readBinaryFile(sumA.reports[i].cookedPath);
        const auto bytesB = readBinaryFile(sumB.reports[i].cookedPath);
        CHECK(!bytesA.empty());
        CHECK(bytesA == bytesB);

        if (sumA.reports[i].logicalPath == "meshes/sphere.obj") {
            checkedMeshStats = true;
            // meshoptimizer must improve ACMR and generate 3 LOD levels
            CHECK(sumA.reports[i].meshAcmrAfter < sumA.reports[i].meshAcmrBefore);
            CHECK(sumA.reports[i].meshLodCount == 3u);

            assets::CookedMeshData meshData{};
            REQUIRE(assets::CookedMeshData::deserialize(bytesA, meshData));
            REQUIRE(meshData.lods.size() == 3u);
            CHECK(meshData.lods[0].indices.size() > meshData.lods[1].indices.size());
            CHECK(meshData.lods[1].indices.size() > meshData.lods[2].indices.size());
            CHECK(meshData.lods[0].subMeshes.size() == 2u);
            // Verify MikkTSpace tangent unit length & handedness
            const float tanLen = glm::length(glm::vec3(meshData.lods[0].vertices[0].tangent));
            CHECK(std::abs(tanLen - 1.0f) < 1e-3f);
            CHECK(std::abs(std::abs(meshData.lods[0].vertices[0].tangent.w) - 1.0f) < 1e-3f);
        }
        if (sumA.reports[i].logicalPath == "textures/hero_albedo.tga") {
            assets::CookedTextureData tex{};
            REQUIRE(assets::CookedTextureData::deserialize(bytesA, tex));
            CHECK(tex.format == rhi::TextureFormat::BC7_SRGB);
            CHECK(tex.mips.size() == 5u); // 16x16 -> 8 -> 4 -> 2 -> 1
        }
        if (sumA.reports[i].logicalPath == "textures/hero_normal.tga") {
            assets::CookedTextureData tex{};
            REQUIRE(assets::CookedTextureData::deserialize(bytesA, tex));
            CHECK(tex.format == rhi::TextureFormat::BC5_UNORM);
            CHECK(tex.mips.size() == 5u);
        }
        if (sumA.reports[i].logicalPath == "shaders/hero.shader") {
            assets::CookedShaderData shd{};
            REQUIRE(assets::CookedShaderData::deserialize(bytesA, shd));
            CHECK(!shd.isCompute);
            CHECK(shd.permutations.size() == 3u); // "", "ALPHA_MASK=1;", "ALPHA_MASK=1;SKINNED=1;"
            const auto* maskPerm = shd.findPermutation("ALPHA_MASK=1;");
            REQUIRE(maskPerm != nullptr);
            if (maskPerm == nullptr) {
                return;
            }
            CHECK(maskPerm->fragmentSource.find("#define ALPHA_MASK 1") != std::string::npos);
            CHECK(maskPerm->fragmentSource.find("applyTint") != std::string::npos);
            CHECK(maskPerm->fragmentSource.find("#include") == std::string::npos);
        }
        if (sumA.reports[i].logicalPath == "scenes/outpost.scene") {
            // Since M4-04 the declarative `.scene` (document format v1) is
            // upgraded and cooked as a level: an entity table of reflected
            // components instead of a node list.
            CHECK(sumA.reports[i].assetType == assets::AssetType::Level);
            assets::CookedLevelData lvl{};
            REQUIRE(assets::CookedLevelData::deserialize(bytesA, lvl));
            REQUIRE(lvl.entities.size() == 2u);
            if (lvl.entities.size() != 2u) {
                continue;
            }
            CHECK(lvl.name == "OutpostLevel");
            ECSManager lvlEcs;
            Scene lvlScene(lvlEcs);
            const auto inst = scene::instantiateCookedEntities(lvl.entities, lvlScene,
                                                               scene::defaultComponentRegistry());
            REQUIRE(inst.ok);
            const Entity beacon = inst.entities[1];
            // Exact double-precision preservation (D-13)
            const glm::dvec3 p = lvlScene.transform(beacon)->position();
            CHECK(p.x == 125432.875);
            CHECK(p.y == -18.25);
            CHECK(p.z == -98765.125);
            CHECK(lvlEcs.tryGetComponent<Hierarchy>(beacon)->parent == inst.entities[0].index());
            const auto* mr = lvlEcs.tryGetComponent<MeshRendererComponent>(beacon);
            CHECK(mr != nullptr && mr->mesh.valid() && mr->materials.size() == 2u);
            const auto* audio = lvlEcs.tryGetComponent<AudioEmitterComponent>(beacon);
            CHECK(audio != nullptr && audio->clip.valid());
            CHECK(lvlEcs.tryGetComponent<LightComponent>(inst.entities[0]) != nullptr);
            CHECK(std::find(lvl.dependencies.begin(), lvl.dependencies.end(), mr->mesh) !=
                  lvl.dependencies.end());
        }
    }
    CHECK(checkedMeshStats);

    // WAV metadata-stripping determinism: different RIFF JUNK timestamp produces identical payload
    const auto wavWithJunkB =
        assets::encodePcm16ToWav(44100, 2, toneSamples, "Different_DAW_Timestamp_2099_12_31");
    assets::CookedAudioData audA{};
    assets::CookedAudioData audB{};
    const auto audGuid = assets::AssetGuid::fromPathDeterministic("audio/ambience.wav");
    REQUIRE(assets::decodeWavToCookedAudio(wavWithJunkA, audGuid, "audio/ambience.wav", false,
                                           false, false, audA));
    REQUIRE(assets::decodeWavToCookedAudio(wavWithJunkB, audGuid, "audio/ambience.wav", false,
                                           false, false, audB));
    CHECK(audA.serialize() == audB.serialize());
    CHECK(audA.sampleRate == 44100u);
    CHECK(audA.channels == 2u);
    CHECK(audA.frameCount() == 4410u);

    // --- Incremental no-op run: 0 assets cooked, 9 skipped ---
    const cook::CookSummary incNoop = cook::AssetCooker::execute(optsA);
    REQUIRE(incNoop.success);
    CHECK(incNoop.cookedAssets == 0u);
    CHECK(incNoop.upToDateAssets == 10u);

    // --- Cascade rebuild on `#include` edit ---
    // Editing `shaders/common_math.glsl` must recook:
    //   1) common_math.glsl
    //   2) hero.frag (includes common_math.glsl)
    //   3) hero.shader (uses hero.frag)
    //   4) materials/hero.mat (references hero.shader)
    //   5) scenes/outpost.scene (references materials/hero.mat)
    // while skipping sphere.obj, hero_albedo.tga, hero_normal.tga, hero.vert, ambience.wav!
    const std::string originalCommonGlsl =
        "vec3 applyTint(vec3 c, float factor) { return c * factor; }\n";
    writeTextFile(srcDir / "shaders/common_math.glsl",
                  "vec3 applyTint(vec3 c, float factor) { return c * (factor * 2.0); }\n");

    cook::CookOptions checkStale = optsA;
    checkStale.checkOnly = true;
    const cook::CookSummary checkRes = cook::AssetCooker::execute(checkStale);
    CHECK(!checkRes.success);
    CHECK(checkRes.staleAssets == 6u);
    CHECK(checkRes.upToDateAssets == 4u);

    const cook::CookSummary cascadeSum = cook::AssetCooker::execute(optsA);
    REQUIRE(cascadeSum.success);
    CHECK(cascadeSum.cookedAssets == 6u);
    CHECK(cascadeSum.upToDateAssets == 4u);

    // --- Reverting `common_math.glsl` restores all 6 directly from content-addressed blobs/ ---
    writeTextFile(srcDir / "shaders/common_math.glsl", originalCommonGlsl);
    const cook::CookSummary blobRestoreSum = cook::AssetCooker::execute(optsA);
    REQUIRE(blobRestoreSum.success);
    CHECK(blobRestoreSum.cookedAssets == 0u);
    CHECK(blobRestoreSum.restoredFromBlobAssets == 6u);
    CHECK(blobRestoreSum.upToDateAssets == 4u);
    // --- Verify mode passes on intact cache and fails when 1 payload bit is flipped ---
    cook::CookOptions verifyOpts{};
    verifyOpts.outputCacheRoot = cacheDirA;
    verifyOpts.verifyOnly = true;
    const cook::CookSummary verifyOk = cook::AssetCooker::execute(verifyOpts);
    CHECK(verifyOk.success);
    CHECK(verifyOk.verifiedAssets == 10u);

    // Corrupt 1 bit in the cooked sphere `.gemesh` payload
    const auto spherePath = sumA.reports[0].cookedPath;
    auto corrupted = readBinaryFile(spherePath);
    REQUIRE(corrupted.size() > assets::kCookedBinaryHeaderSize + 8u);
    corrupted.back() ^= 0x01u;
    writeBinaryFile(spherePath, corrupted);

    assets::CookedMeshData shouldFail{};
    std::string corruptErr;
    CHECK(!assets::CookedMeshData::deserialize(corrupted, shouldFail, &corruptErr));
    CHECK(corruptErr.find("SHA-256") != std::string::npos);

    const cook::CookSummary verifyFail = cook::AssetCooker::execute(verifyOpts);
    CHECK(!verifyFail.success);
    CHECK(!verifyFail.errors.empty());

#ifdef GECOOK_EXECUTABLE_PATH
    // --- Standalone `gecook` CLI executable smoke & exit-code verification ---
    const auto cliCacheDir = tmp.dir / "cli_cache";
    const std::string gecookBin = GECOOK_EXECUTABLE_PATH;
    CHECK(runCliProcess(gecookBin,
                        {"--source", srcDir.string(), "--output", cliCacheDir.string()}) == 0);
    CHECK(runCliProcess(gecookBin, {"--source", srcDir.string(), "--output", cliCacheDir.string(),
                                    "--check"}) == 0);
    CHECK(runCliProcess(gecookBin, {"--output", cliCacheDir.string(), "--verify"}) == 0);
#endif

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
    // --- Runtime AssetSystem loading from cooked binary cache on MockDevice ---
    auto mockDev = rhi::createMockDevice();
    assets::AssetSystem sys(*mockDev);
    REQUIRE(sys.setCookCacheRoot(cacheDirB));

    auto runtimeMeshH = sys.loadMesh("meshes/sphere.obj");
    auto runtimeMesh = runtimeMeshH.get();
    REQUIRE(runtimeMesh != nullptr);
    if (!runtimeMesh) {
        return;
    }
    CHECK(runtimeMesh->lodCount() == 3u);

    auto runtimeTexH = sys.loadTexture("textures/hero_albedo.tga");
    auto runtimeTex = runtimeTexH.get();
    REQUIRE(runtimeTex != nullptr);
    if (!runtimeTex) {
        return;
    }
    CHECK(runtimeTex->width() == 16u);
    CHECK(runtimeTex->format() == rhi::TextureFormat::BC7_SRGB);

    auto runtimeMatH = sys.loadMaterial("materials/hero.mat");
    auto runtimeMat = runtimeMatH.get();
    REQUIRE(runtimeMat != nullptr);
    if (!runtimeMat) {
        return;
    }
    CHECK(runtimeMat->baseColorTexture != nullptr);
    CHECK(runtimeMat->normalTexture != nullptr);
    CHECK(runtimeMat->doubleSided);

    render::ShaderPermutationSet permSet;
    permSet.setFlag("ALPHA_MASK", true);
    auto runtimeShaderH = sys.loadShader("shaders/hero.shader", "", permSet);
    auto runtimeShader = runtimeShaderH.get();
    REQUIRE(runtimeShader != nullptr);
    if (!runtimeShader) {
        return;
    }
    CHECK(runtimeShader->program() != nullptr);

    auto runtimeAudioH = sys.loadAudio("audio/ambience.wav");
    auto runtimeAudio = runtimeAudioH.get();
    REQUIRE(runtimeAudio != nullptr);
    if (!runtimeAudio) {
        return;
    }
    CHECK(runtimeAudio->sampleRate == 44100u);
    CHECK(runtimeAudio->channels == 2u);
#endif
}

TEST_CASE("M4-02: a shader #include may not leave the source root, but a name may start with '..'")
{
    TempDirScope tmp("gecook_include_root");
    const auto srcDir = tmp.dir / "src_assets";

    // A root-level include whose name starts with two dots (the scanner skips
    // dot-files, so it is not an asset itself) is still inside the root.
    writeTextFile(srcDir / "..dots.glsl", "vec3 tint(vec3 c) { return c; }\n");
    writeTextFile(srcDir / "shaders/inside.frag",
                  "#version 460 core\n"
                  "#include \"..dots.glsl\"\n"
                  "layout(location = 0) out vec4 FragColor;\n"
                  "void main() { FragColor = vec4(tint(vec3(1.0)), 1.0); }\n");
    {
        cook::CookOptions opts{};
        opts.sourceRoot = srcDir;
        opts.outputCacheRoot = tmp.dir / "cache_inside";
        const cook::CookSummary sum = cook::AssetCooker::execute(opts);
        CHECK(sum.success);
        CHECK(sum.errors.empty());
    }

    // An include that climbs out of the source root is rejected.
    writeTextFile(tmp.dir / "outside.glsl", "vec3 leaked() { return vec3(1.0); }\n");
    writeTextFile(srcDir / "shaders/escape.frag",
                  "#version 460 core\n"
                  "#include \"../../outside.glsl\"\n"
                  "layout(location = 0) out vec4 FragColor;\n"
                  "void main() { FragColor = vec4(leaked(), 1.0); }\n");
    {
        cook::CookOptions opts{};
        opts.sourceRoot = srcDir;
        opts.outputCacheRoot = tmp.dir / "cache_escape";
        const cook::CookSummary sum = cook::AssetCooker::execute(opts);
        CHECK(!sum.success);
        bool reported = false;
        for (const std::string& error : sum.errors) {
            reported = reported || error.find("escapes source root") != std::string::npos;
        }
        CHECK(reported);
    }
}

TEST_CASE("M4-02: glTF 2.0 scene offline cooking and KTX2 / HDR texture cooking")
{
    TempDirScope tmp("gecook_gltf_ktx2");
    const auto srcDir = tmp.dir / "src";
    const auto outDir = tmp.dir / "cooked";

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
    // Build a valid UASTC KTX2 texture and cook it via gecook
    std::vector<std::uint8_t> rgba4x4(std::size_t{4} * 4u * 4u, 200u);
    const auto ktx2Bytes = render::buildTestUastcKtx2(rgba4x4.data(), 4, 4, true);
    writeBinaryFile(srcDir / "textures/tile.ktx2", ktx2Bytes);
#endif

    // Write a minimal valid Radiance .hdr image (2x2 RGBE)
    const std::string hdrHeader = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 2\n";
    std::vector<std::uint8_t> hdrBytes(hdrHeader.begin(), hdrHeader.end());
    // 4 uncompressed RGBE pixels: (R=1.0, G=0.5, B=0.25 -> mantissas 128, 64, 32, exp 128)
    for (int i = 0; i < 4; ++i) {
        hdrBytes.push_back(128u);
        hdrBytes.push_back(64u);
        hdrBytes.push_back(32u);
        hdrBytes.push_back(128u);
    }
    writeBinaryFile(srcDir / "textures/sky.hdr", hdrBytes);

    // Write a minimal self-contained glTF 2.0 scene with an embedded data-URI buffer
    // (1 triangle + 1 directional KHR_lights_punctual light)
    std::vector<float> triData = {
        // positions (3 * vec3)
        -1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.5f, 0.0f,
    };
    std::vector<std::uint8_t> binBuf(triData.size() * sizeof(float));
    std::memcpy(binBuf.data(), triData.data(), binBuf.size());
    writeBinaryFile(srcDir / "levels/mini.bin", binBuf);

    const std::string miniGltf = R"({
  "asset": { "version": "2.0" },
  "extensionsUsed": [ "KHR_lights_punctual" ],
  "extensions": {
    "KHR_lights_punctual": {
      "lights": [
        { "type": "directional", "color": [1.0, 0.9, 0.8], "intensity": 3.0 }
      ]
    }
  },
  "buffers": [
    { "uri": "mini.bin", "byteLength": 36 }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 36, "target": 34962 }
  ],
  "accessors": [
    {
      "bufferView": 0,
      "componentType": 5126,
      "count": 3,
      "type": "VEC3",
      "min": [-1.0, 0.0, 0.0],
      "max": [1.0, 1.5, 0.0]
    }
  ],
  "materials": [
    {
      "name": "TriMat",
      "pbrMetallicRoughness": {
        "baseColorFactor": [0.8, 0.2, 0.2, 1.0],
        "metallicFactor": 0.1,
        "roughnessFactor": 0.6
      }
    }
  ],
  "meshes": [
    {
      "name": "TriMesh",
      "primitives": [
        { "attributes": { "POSITION": 0 }, "material": 0 }
      ]
    }
  ],
  "nodes": [
    {
      "name": "TriNode",
      "translation": [12.5, 3.0, -4.0],
      "mesh": 0
    },
    {
      "name": "SunNode",
      "extensions": { "KHR_lights_punctual": { "light": 0 } }
    }
  ],
  "scenes": [
    { "nodes": [0, 1] }
  ],
  "scene": 0
})";
    writeTextFile(srcDir / "levels/mini.gltf", miniGltf);

    cook::CookOptions opts{};
    opts.sourceRoot = srcDir;
    opts.outputCacheRoot = outDir;
    const cook::CookSummary res = cook::AssetCooker::execute(opts);
    REQUIRE(res.success);

    assets::AssetDatabase db(srcDir, outDir);
    REQUIRE(db.scan(false));

    const auto* hdrEntry = db.cookCache().findByLogicalPath("textures/sky.hdr");
    REQUIRE(hdrEntry != nullptr);
    if (hdrEntry == nullptr) {
        return;
    }
    const auto cookedHdrBytes = readBinaryFile(outDir / hdrEntry->cookedRelativePath);
    assets::CookedTextureData cookedHdr{};
    REQUIRE(assets::CookedTextureData::deserialize(cookedHdrBytes, cookedHdr));
    CHECK(cookedHdr.format == rhi::TextureFormat::RGBA16F);
    CHECK(cookedHdr.mips.size() == 2u);

    const auto* gltfEntry = db.cookCache().findByLogicalPath("levels/mini.gltf");
    REQUIRE(gltfEntry != nullptr);
    if (gltfEntry == nullptr) {
        return;
    }
    const auto cookedSceneBytes = readBinaryFile(outDir / gltfEntry->cookedRelativePath);
    assets::CookedSceneData cookedScene{};
    REQUIRE(assets::CookedSceneData::deserialize(cookedSceneBytes, cookedScene));
    CHECK(cookedScene.embeddedMeshes.size() == 1u);
    CHECK(cookedScene.embeddedMaterials.size() == 1u);
    CHECK(cookedScene.lights.size() == 1u);
    CHECK(cookedScene.nodes.size() == 2u);
    CHECK(cookedScene.nodes[0].translation == glm::dvec3(12.5, 3.0, -4.0));

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
    auto mockDev = rhi::createMockDevice();
    assets::AssetSystem sys(*mockDev);
    REQUIRE(sys.setCookCacheRoot(outDir));
    auto sceneHandle = sys.loadScene("levels/mini.gltf");
    auto sceneAsset = sceneHandle.get();
    REQUIRE(sceneAsset != nullptr);
    if (!sceneAsset) {
        return;
    }
    CHECK(sceneAsset->meshes.size() == 1u);

    ECSManager ecs;
    Scene runtimeScene(ecs);
    const auto spawned = sceneAsset->instantiateInto(runtimeScene);
    CHECK(spawned.size() == 2u);
#endif
}
