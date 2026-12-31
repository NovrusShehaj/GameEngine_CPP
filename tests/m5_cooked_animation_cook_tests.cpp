// tests/m5_cooked_animation_cook_tests.cpp
// R5-01 end to end: a glTF with a skin and two animations is cooked by `gecook`
// into `.geskel`/`.geclip` artifacts, packed into a `.gepak`, and loaded back
// through `AssetSystem` as runtime skeletons and clips.
//
// This is the path a shipped game takes, and it is the one the plan's R5-01
// acceptance criteria name ("cooker -> pak -> runtime tests"). The payload and
// runtime-builder unit tests live in m5_cooked_animation_tests.cpp.
#include "animation/animation_player.h"
#include "animation/skeleton.h"
#include "assets/asset_database.h"
#include "assets/asset_system.h"
#include "assets/cooked_formats.h"
#include "assets/pak_archive.h"
#include "gecook/cooker.h"
#include "testing_framework.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
#include "rhi/rhi_device.h"
#endif

#ifdef _WIN32
#include <process.h>
#define GE_R501_PID _getpid()
#else
#include <unistd.h>
#define GE_R501_PID getpid()
#endif

using namespace ge;
using namespace ge::animation;

namespace
{

struct ScopedTempDir {
    std::filesystem::path dir;

    explicit ScopedTempDir(const std::string& name)
    {
        dir = std::filesystem::temp_directory_path() /
              ("ge_r501_" + name + "_" + std::to_string(GE_R501_PID));
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
    }

    ScopedTempDir(const ScopedTempDir&) = delete;
    ScopedTempDir& operator=(const ScopedTempDir&) = delete;
    ScopedTempDir(ScopedTempDir&&) = delete;
    ScopedTempDir& operator=(ScopedTempDir&&) = delete;

    ~ScopedTempDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void writeText(const std::filesystem::path& p, std::string_view text)
{
    std::error_code ec;
    if (p.has_parent_path()) {
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

// AssetSystem is constructed with a device in windowed builds and without one
// headless (D-10), so the tests build whichever this build has.
#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
std::unique_ptr<rhi::IDevice> g_mockDevice;
assets::AssetSystem makeAssetSystem()
{
    g_mockDevice = rhi::createMockDevice();
    return assets::AssetSystem(*g_mockDevice);
}
#else
assets::AssetSystem makeAssetSystem()
{
    return assets::AssetSystem();
}
#endif

void writeBinary(const std::filesystem::path& p, std::span<const std::uint8_t> bytes)
{
    std::error_code ec;
    if (p.has_parent_path()) {
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
}

// A three-joint skinned glTF: root -> spine -> head. The mesh is a single
// triangle attached to the root node with JOINTS_0/WEIGHTS_0 attributes, and two
// animations rotate the spine.
//
// The skin's `joints` array is deliberately NOT in depth-first order ([head,
// root, spine]) so the cooker has to reorder it. A channel addresses joints by
// this array, so getting the mapping wrong puts the animation on the wrong bone
// -- which a depth-first fixture would hide.
//
// Everything is in one embedded buffer. The layout is:
//   [0]  positions      3 x vec3  (36 bytes)
//   [36] joints         3 x vec4  u8/u16 normalized -> stored as u8 vec4 (12)
//   [48] weights        3 x vec4  float (48)
//   [96] inverse bind   3 x mat4  float (192)
//   [288] anim0 times   2 x float (8)
//   [296] anim0 rots    2 x vec4  (32)
//   [328] anim1 times   3 x float (12)
//   [340] anim1 rots    3 x vec4  (48)
// Total 388 bytes.
// The same rig with two skins over the same joints, which is how a model with a
// first-person and a third-person rig can look. Both skins produce a clip for
// every animation, so their logical paths must be distinct.
std::string buildTwoSkinGltf(std::string oneSkin)
{
    const std::string needle = R"("skins": [
    {
      "name": "Rig",
      "inverseBindMatrices": 3,
      "joints": [2, 0, 1]
    }
  ],)";
    const std::string replacement = R"("skins": [
    {
      "name": "Rig",
      "inverseBindMatrices": 3,
      "joints": [2, 0, 1]
    },
    {
      "name": "RigLod",
      "inverseBindMatrices": 3,
      "joints": [2, 0, 1]
    }
  ],)";
    const std::size_t at = oneSkin.find(needle);
    if (at == std::string::npos) {
        return oneSkin;
    }
    oneSkin.replace(at, needle.size(), replacement);
    return oneSkin;
}

std::string buildSkinnedGltf()
{
    std::vector<std::uint8_t> buffer(388, 0u);
    const auto putF = [&buffer](std::size_t offset, float v) {
        std::memcpy(buffer.data() + offset, &v, sizeof(float));
    };

    // Positions: a triangle.
    putF(0, 0.0f);
    putF(4, 0.0f);
    putF(8, 0.0f);
    putF(12, 1.0f);
    putF(16, 0.0f);
    putF(20, 0.0f);
    putF(24, 0.0f);
    putF(28, 1.0f);
    putF(32, 0.0f);

    // Joints: every vertex fully weighted to the head joint (index 2).
    for (int v = 0; v < 3; ++v) {
        buffer[36 + static_cast<std::size_t>(v) * 4 + 0] = 2u;
    }
    // Weights: 1.0 in the first slot.
    for (int v = 0; v < 3; ++v) {
        putF(48 + static_cast<std::size_t>(v) * 16, 1.0f);
    }

    // Inverse bind matrices: identity for every joint (the rest pose carries the
    // real transforms, and the runtime derives the inverse bind from it).
    for (int joint = 0; joint < 3; ++joint) {
        const std::size_t base = 96 + static_cast<std::size_t>(joint) * 64;
        putF(base + 0, 1.0f);
        putF(base + 20, 1.0f);
        putF(base + 40, 1.0f);
        putF(base + 60, 1.0f);
    }

    // anim0 ("wave"): 0 -> 90 degrees about Z, two keys.
    putF(288, 0.0f);
    putF(292, 1.0f);
    putF(296, 0.0f);
    putF(300, 0.0f);
    putF(304, 0.0f);
    putF(308, 1.0f);
    putF(312, 0.0f);
    putF(316, 0.0f);
    const float halfAngle = 0.70710678f;
    putF(328 - 32 + 32, 0.0f); // placeholder overwritten below
    // Second key at 328 is the times accessor; rotations end at 328.
    putF(296 + 16, 0.0f);
    putF(296 + 20, 0.0f);
    putF(296 + 24, halfAngle);
    putF(296 + 28, halfAngle);

    // anim1 ("nod"): three keys about X, 0 -> 45 -> 0 degrees.
    putF(328, 0.0f);
    putF(332, 0.5f);
    putF(336, 1.0f);
    const float q45 = 0.38268343f;
    const float q45w = 0.92387953f;
    putF(340, 0.0f);
    putF(344, 0.0f);
    putF(348, 0.0f);
    putF(352, 1.0f);
    putF(356, q45);
    putF(360, 0.0f);
    putF(364, 0.0f);
    putF(368, q45w);
    putF(372, 0.0f);
    putF(376, 0.0f);
    putF(380, 0.0f);
    putF(384, 1.0f);

    // Encode the buffer as base64 for the data URI.
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string base64;
    base64.reserve(((buffer.size() + 2u) / 3u) * 4u);
    for (std::size_t i = 0; i < buffer.size(); i += 3u) {
        const std::uint32_t b0 = buffer[i];
        const std::uint32_t b1 = i + 1 < buffer.size() ? buffer[i + 1] : 0u;
        const std::uint32_t b2 = i + 2 < buffer.size() ? buffer[i + 2] : 0u;
        const std::uint32_t triple = (b0 << 16u) | (b1 << 8u) | b2;
        base64.push_back(kAlphabet[(triple >> 18u) & 0x3Fu]);
        base64.push_back(kAlphabet[(triple >> 12u) & 0x3Fu]);
        base64.push_back(i + 1 < buffer.size() ? kAlphabet[(triple >> 6u) & 0x3Fu] : '=');
        base64.push_back(i + 2 < buffer.size() ? kAlphabet[triple & 0x3Fu] : '=');
    }

    return R"({
  "asset": { "version": "2.0" },
  "buffers": [
    { "uri": "data:application/octet-stream;base64,)" +
           base64 + R"(", "byteLength": 388 }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0,   "byteLength": 36,  "target": 34962 },
    { "buffer": 0, "byteOffset": 36,  "byteLength": 12,  "target": 34962 },
    { "buffer": 0, "byteOffset": 48,  "byteLength": 48,  "target": 34962 },
    { "buffer": 0, "byteOffset": 96,  "byteLength": 192 },
    { "buffer": 0, "byteOffset": 288, "byteLength": 40 },
    { "buffer": 0, "byteOffset": 328, "byteLength": 60 }
  ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
      "min": [0.0, 0.0, 0.0], "max": [1.0, 1.0, 0.0] },
    { "bufferView": 1, "componentType": 5121, "count": 3, "type": "VEC4", "normalized": false },
    { "bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC4" },
    { "bufferView": 3, "componentType": 5126, "count": 3, "type": "MAT4" },
    { "bufferView": 4, "byteOffset": 0,  "componentType": 5126, "count": 2, "type": "SCALAR",
      "min": [0.0], "max": [1.0] },
    { "bufferView": 4, "byteOffset": 8,  "componentType": 5126, "count": 2, "type": "VEC4" },
    { "bufferView": 5, "byteOffset": 0,  "componentType": 5126, "count": 3, "type": "SCALAR",
      "min": [0.0], "max": [1.0] },
    { "bufferView": 5, "byteOffset": 12, "componentType": 5126, "count": 3, "type": "VEC4" }
  ],
  "materials": [ { "name": "SkinMat", "pbrMetallicRoughness": { "baseColorFactor": [0.7, 0.6, 0.5, 1.0] } } ],
  "meshes": [
    {
      "name": "TriMesh",
      "primitives": [
        { "attributes": { "POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2 }, "material": 0 }
      ]
    }
  ],
  "skins": [
    {
      "name": "Rig",
      "inverseBindMatrices": 3,
      "joints": [2, 0, 1]
    }
  ],
  "animations": [
    {
      "name": "wave",
      "samplers": [ { "input": 4, "output": 5, "interpolation": "LINEAR" } ],
      "channels": [ { "sampler": 0, "target": { "node": 1, "path": "rotation" } } ]
    },
    {
      "name": "nod",
      "samplers": [ { "input": 6, "output": 7, "interpolation": "LINEAR" } ],
      "channels": [ { "sampler": 0, "target": { "node": 2, "path": "rotation" } } ]
    }
  ],
  "nodes": [
    { "name": "root",   "mesh": 0, "skin": 0, "children": [1] },
    { "name": "spine",  "translation": [0.0, 1.0, 0.0], "children": [2] },
    { "name": "head",   "translation": [0.0, 0.5, 0.0] }
  ],
  "scenes": [ { "nodes": [0] } ],
  "scene": 0
})";
}

// Every cooked skeleton/clip entry in the manifest, in GUID order.
struct AnimationEntries {
    std::vector<assets::CookCacheEntry> skeletons;
    std::vector<assets::CookCacheEntry> clips;
};

std::vector<std::uint8_t> readEntry(const std::filesystem::path& cacheDir,
                                    const assets::CookCacheEntry& entry)
{
    std::ifstream in(cacheDir / entry.cookedRelativePath, std::ios::binary | std::ios::ate);
    if (!in) {
        return {};
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(in.tellg()));
    in.seekg(0, std::ios::beg);
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return bytes;
}

AnimationEntries animationEntriesOf(const assets::CookCache& cache)
{
    AnimationEntries out;
    for (const auto& [guid, entry] : cache.entries()) {
        (void)guid;
        if (entry.assetType == assets::AssetType::Skeleton) {
            out.skeletons.push_back(entry);
        } else if (entry.assetType == assets::AssetType::Clip) {
            out.clips.push_back(entry);
        }
    }
    return out;
}

// Manifest order is GUID order, which is not cook order, so a test that needs a
// particular clip looks it up by the name recorded in its payload.
const assets::CookCacheEntry* clipNamed(const AnimationEntries& entries,
                                        const std::filesystem::path& cacheDir,
                                        std::string_view name)
{
    for (const assets::CookCacheEntry& entry : entries.clips) {
        assets::CookedClipData clip{};
        if (assets::CookedClipData::deserialize(readEntry(cacheDir, entry), clip) &&
            clip.name == name) {
            return &entry;
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("R5-01: gecook cooks a skinned glTF into skeleton and clip artifacts")
{
    ScopedTempDir tmp("cook");
    const std::filesystem::path srcDir = tmp.dir / "src";
    const std::filesystem::path cacheDir = tmp.dir / "cache";
    writeText(srcDir / "models/rigged.gltf", buildSkinnedGltf());

    cook::CookOptions opts{};
    opts.sourceRoot = srcDir;
    opts.outputCacheRoot = cacheDir;
    const cook::CookSummary summary = cook::AssetCooker::execute(opts);
    for (const std::string& err : summary.errors) {
        std::printf("  cook error: %s\n", err.c_str());
    }
    REQUIRE(summary.success);

    assets::AssetDatabase db(srcDir, cacheDir);
    REQUIRE(db.scan(false));
    const AnimationEntries entries = animationEntriesOf(db.cookCache());

    // One skin -> one skeleton; two animations -> two clips.
    REQUIRE(entries.skeletons.size() == 1u);
    REQUIRE(entries.clips.size() == 2u);

    const auto skeletonBytes = [&](const assets::CookCacheEntry& e) {
        std::ifstream in(cacheDir / e.cookedRelativePath, std::ios::binary | std::ios::ate);
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(in.tellg()));
        in.seekg(0, std::ios::beg);
        in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return bytes;
    };

    assets::CookedSkeletonData cookedSkeleton{};
    REQUIRE(assets::CookedSkeletonData::deserialize(skeletonBytes(entries.skeletons[0]),
                                                    cookedSkeleton));
    CHECK(cookedSkeleton.jointCount() == 3u);
    CHECK(cookedSkeleton.jointNames[0] == "root");
    CHECK(cookedSkeleton.jointNames[1] == "spine");
    CHECK(cookedSkeleton.jointNames[2] == "head");
    CHECK(cookedSkeleton.jointParents[0] == -1);
    CHECK(cookedSkeleton.jointParents[1] == 0);
    CHECK(cookedSkeleton.jointParents[2] == 1);
    // The rest pose comes from the glTF node translations.
    CHECK(std::abs(cookedSkeleton.restTranslations[1].y - 1.0f) < 1.0e-5f);
    CHECK(std::abs(cookedSkeleton.restTranslations[2].y - 0.5f) < 1.0e-5f);

    // Every clip names that skeleton and its identity hash, which is what makes
    // a stale clip an error at load time.
    for (const assets::CookCacheEntry& clipEntry : entries.clips) {
        assets::CookedClipData clip{};
        REQUIRE(assets::CookedClipData::deserialize(skeletonBytes(clipEntry), clip));
        CHECK(clip.valid());
        CHECK(clip.skeletonGuid == cookedSkeleton.guid);
        CHECK(clip.skeletonIdentityHash == cookedSkeleton.jointIdentityHash);
        CHECK(clip.jointCount == cookedSkeleton.jointCount());
        // Resampled at the default 30 Hz.
        CHECK(std::abs(clip.sampleRate - 30.0f) < 1.0e-5f);
        CHECK(clip.sampleCount >= 2u);
    }

    // `verifyCookCache` re-reads and fully deserializes every entry, including
    // the new animation types.
    std::size_t verified = 0;
    std::vector<std::string> verifyErrors;
    CHECK(cook::AssetCooker::verifyCookCache(cacheDir, verified, verifyErrors));
    for (const std::string& err : verifyErrors) {
        std::printf("  verify error: %s\n", err.c_str());
    }
    CHECK(verified == db.cookCache().entries().size());
}

TEST_CASE("R5-01: cooking is deterministic and recooking an unchanged scene is a no-op")
{
    ScopedTempDir tmp("deterministic");
    const std::filesystem::path srcDir = tmp.dir / "src";
    writeText(srcDir / "models/rigged.gltf", buildSkinnedGltf());

    cook::CookOptions first{};
    first.sourceRoot = srcDir;
    first.outputCacheRoot = tmp.dir / "cache_a";
    REQUIRE(cook::AssetCooker::execute(first).success);

    cook::CookOptions second{};
    second.sourceRoot = srcDir;
    second.outputCacheRoot = tmp.dir / "cache_b";
    REQUIRE(cook::AssetCooker::execute(second).success);

    assets::AssetDatabase dbA(srcDir, tmp.dir / "cache_a");
    REQUIRE(dbA.scan(false));
    assets::AssetDatabase dbB(srcDir, tmp.dir / "cache_b");
    REQUIRE(dbB.scan(false));

    const AnimationEntries a = animationEntriesOf(dbA.cookCache());
    const AnimationEntries b = animationEntriesOf(dbB.cookCache());
    REQUIRE(a.skeletons.size() == b.skeletons.size());
    REQUIRE(a.clips.size() == b.clips.size());
    for (std::size_t i = 0; i < a.clips.size(); ++i) {
        CHECK(a.clips[i].guid == b.clips[i].guid);
        CHECK(a.clips[i].cookedPayloadHash == b.clips[i].cookedPayloadHash);
    }

    // A second run against the same cache finds everything up to date.
    cook::CookOptions again{};
    again.sourceRoot = srcDir;
    again.outputCacheRoot = tmp.dir / "cache_a";
    const cook::CookSummary resummary = cook::AssetCooker::execute(again);
    REQUIRE(resummary.success);
    CHECK(resummary.cookedAssets == 0u);
    CHECK(resummary.upToDateAssets == resummary.totalAssets);
}

TEST_CASE("R5-01: a cooked skeleton and clip load through AssetSystem and pose the player")
{
    ScopedTempDir tmp("runtime");
    const std::filesystem::path srcDir = tmp.dir / "src";
    const std::filesystem::path cacheDir = tmp.dir / "cache";
    writeText(srcDir / "models/rigged.gltf", buildSkinnedGltf());

    cook::CookOptions opts{};
    opts.sourceRoot = srcDir;
    opts.outputCacheRoot = cacheDir;
    REQUIRE(cook::AssetCooker::execute(opts).success);

    assets::AssetDatabase db(srcDir, cacheDir);
    REQUIRE(db.scan(false));
    const AnimationEntries entries = animationEntriesOf(db.cookCache());
    REQUIRE(entries.skeletons.size() == 1u);
    REQUIRE(entries.clips.size() == 2u);

    assets::AssetSystem sys = makeAssetSystem();
    REQUIRE(sys.setCookCacheRoot(cacheDir));

    assets::SkeletonHandle skeleton = sys.loadSkeleton(entries.skeletons[0].guid);
    REQUIRE(!skeleton.isFailed());
    REQUIRE(skeleton.isReady());
    std::shared_ptr<const Skeleton> runtimeSkeleton = skeleton.get();
    REQUIRE(runtimeSkeleton != nullptr);
    CHECK(runtimeSkeleton->jointCount() == 3u);
    CHECK(runtimeSkeleton->findJoint("spine") == 1);
    CHECK(sys.residentSkeletonCount() == 1u);

    // A clip resolves its skeleton itself, so the caller only names the clip.
    const assets::CookCacheEntry* waveEntry = clipNamed(entries, cacheDir, "wave");
    REQUIRE(waveEntry != nullptr);
    if (waveEntry == nullptr) {
        return;
    }
    assets::ClipHandle clip = sys.loadClip(waveEntry->guid);
    if (clip.isFailed()) {
        std::printf("  clip load error: %s\n", clip.error().c_str());
    }
    REQUIRE(!clip.isFailed());
    REQUIRE(clip.isReady());
    std::shared_ptr<const Clip> runtimeClip = clip.get();
    REQUIRE(runtimeClip != nullptr);
    CHECK(runtimeClip->name() == "wave");
    CHECK(sys.residentClipCount() == 1u);

    // The clip actually poses the skeleton: the spine rotates away from rest.
    AnimationPlayer player(runtimeSkeleton);
    REQUIRE(player.lastError().empty());
    player.play(runtimeClip, 1.0f, false);
    player.update(0.0f);
    const float startAngle = glm::eulerAngles(glm::quat_cast(player.jointMatrices()[1])).z;
    player.update(0.999f);
    const float endAngle = glm::eulerAngles(glm::quat_cast(player.jointMatrices()[1])).z;
    CHECK(std::abs(startAngle) < 0.2f);
    CHECK(std::abs(std::abs(endAngle) - 1.5707963f) < 0.25f);
}

TEST_CASE("R5-01: a clip refuses to load against a skeleton that changed after the cook")
{
    ScopedTempDir tmp("stale");
    const std::filesystem::path srcDir = tmp.dir / "src";
    const std::filesystem::path cacheDir = tmp.dir / "cache";
    writeText(srcDir / "models/rigged.gltf", buildSkinnedGltf());

    cook::CookOptions opts{};
    opts.sourceRoot = srcDir;
    opts.outputCacheRoot = cacheDir;
    REQUIRE(cook::AssetCooker::execute(opts).success);

    assets::AssetDatabase db(srcDir, cacheDir);
    REQUIRE(db.scan(false));
    const AnimationEntries entries = animationEntriesOf(db.cookCache());
    REQUIRE(entries.skeletons.size() == 1u);
    REQUIRE(!entries.clips.empty());

    // Recook the skeleton artifact with a different rest pose, leaving the clip
    // untouched. The clip's recorded identity hash no longer matches, which is
    // exactly the "asset edited but dependent not recooked" case.
    const std::filesystem::path skeletonPath = cacheDir / entries.skeletons[0].cookedRelativePath;
    {
        std::ifstream in(skeletonPath, std::ios::binary | std::ios::ate);
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(in.tellg()));
        in.seekg(0, std::ios::beg);
        in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        assets::CookedSkeletonData data{};
        REQUIRE(assets::CookedSkeletonData::deserialize(bytes, data));
        data.restTranslations[1].y = 2.0f;
        data.jointIdentityHash = assets::skeletonJointIdentityHash(data);
        const std::vector<std::uint8_t> rewritten = data.serialize();
        writeBinary(skeletonPath, rewritten);
    }

    const assets::CookCacheEntry* waveEntry = clipNamed(entries, cacheDir, "wave");
    REQUIRE(waveEntry != nullptr);
    if (waveEntry == nullptr) {
        return;
    }
    assets::AssetSystem sys = makeAssetSystem();
    REQUIRE(sys.setCookCacheRoot(cacheDir));
    assets::ClipHandle clip = sys.loadClip(waveEntry->guid);
    CHECK(clip.isFailed());
    CHECK(clip.error().find("different skeleton") != std::string::npos);
}

TEST_CASE("R5-01: a cooked pak carries the animation assets and the runtime mounts it")
{
    ScopedTempDir tmp("pak");
    const std::filesystem::path srcDir = tmp.dir / "src";
    const std::filesystem::path cacheDir = tmp.dir / "cache";
    const std::filesystem::path pakPath = tmp.dir / "content.gepak";
    writeText(srcDir / "models/rigged.gltf", buildSkinnedGltf());

    cook::CookOptions opts{};
    opts.sourceRoot = srcDir;
    opts.outputCacheRoot = cacheDir;
    opts.outputPakPath = pakPath;
    const cook::CookSummary summary = cook::AssetCooker::execute(opts);
    REQUIRE(summary.success);
    REQUIRE(std::filesystem::exists(pakPath));

    // The pak's table of contents lists the skeleton and both clips.
    assets::PakArchive pak;
    REQUIRE(pak.openFromFile(pakPath));
    std::size_t animationEntries = 0;
    for (const auto& [guid, info] : pak.entries()) {
        (void)guid;
        if (info.assetType == assets::AssetType::Skeleton ||
            info.assetType == assets::AssetType::Clip) {
            ++animationEntries;
        }
    }
    CHECK(animationEntries == 3u);

    // A runtime that mounts only the pak (no cook cache) still loads them.
    assets::AssetSystem sys = makeAssetSystem();
    REQUIRE(sys.mountPak(pakPath));
    assets::AssetDatabase db(srcDir, cacheDir);
    REQUIRE(db.scan(false));
    const AnimationEntries entries = animationEntriesOf(db.cookCache());

    assets::SkeletonHandle skeleton = sys.loadSkeleton(entries.skeletons[0].guid);
    REQUIRE(!skeleton.isFailed());
    CHECK(skeleton.isReady());
    const assets::CookCacheEntry* waveEntry = clipNamed(entries, cacheDir, "wave");
    REQUIRE(waveEntry != nullptr);
    if (waveEntry == nullptr) {
        return;
    }
    assets::ClipHandle clip = sys.loadClip(waveEntry->guid);
    if (clip.isFailed()) {
        std::printf("  pak clip load error: %s\n", clip.error().c_str());
    }
    REQUIRE(!clip.isFailed());
    CHECK(clip.isReady());
}

TEST_CASE("R5-01: a model with no skin cooks no animation assets")
{
    ScopedTempDir tmp("noskin");
    const std::filesystem::path srcDir = tmp.dir / "src";
    writeText(srcDir / "models/static.gltf", R"({
  "asset": { "version": "2.0" },
  "scenes": [ { "nodes": [0] } ],
  "scene": 0,
  "nodes": [ { "name": "Only" } ]
})");

    cook::CookOptions opts{};
    opts.sourceRoot = srcDir;
    opts.outputCacheRoot = tmp.dir / "cache";
    REQUIRE(cook::AssetCooker::execute(opts).success);

    assets::AssetDatabase db(srcDir, tmp.dir / "cache");
    REQUIRE(db.scan(false));
    const AnimationEntries entries = animationEntriesOf(db.cookCache());
    CHECK(entries.skeletons.empty());
    CHECK(entries.clips.empty());
}

TEST_CASE("R5-01: animation.skip keeps a named animation out of the cook")
{
    ScopedTempDir tmp("skip");
    const std::filesystem::path srcDir = tmp.dir / "src";
    writeText(srcDir / "models/rigged.gltf", buildSkinnedGltf());
    // The sidecar is written by the first scan; the second run honours it.
    {
        assets::AssetDatabase seed(srcDir, tmp.dir / "cache");
        REQUIRE(seed.scan(true));
    }
    // Rewrite the sidecar with the skip list.
    const std::filesystem::path metaPath = srcDir / "models/rigged.gltf.meta";
    {
        assets::AssetMeta meta{};
        std::string err;
        REQUIRE(assets::AssetMeta::loadFromFile(metaPath, meta, &err));
        meta.importSettings.animationSkip = {"nod"};
        REQUIRE(meta.saveToFile(metaPath, &err));
    }

    cook::CookOptions opts{};
    opts.sourceRoot = srcDir;
    opts.outputCacheRoot = tmp.dir / "cache";
    REQUIRE(cook::AssetCooker::execute(opts).success);

    assets::AssetDatabase db(srcDir, tmp.dir / "cache");
    REQUIRE(db.scan(false));
    const AnimationEntries entries = animationEntriesOf(db.cookCache());
    CHECK(entries.skeletons.size() == 1u);
    REQUIRE(entries.clips.size() == 1u);
    assets::CookedClipData clip{};
    REQUIRE(
        assets::CookedClipData::deserialize(readEntry(tmp.dir / "cache", entries.clips[0]), clip));
    CHECK(clip.name == "wave");
}

TEST_CASE("R5-01: a model with several skins gives each clip a distinct logical path")
{
    ScopedTempDir tmp("twoskin");
    const std::filesystem::path srcDir = tmp.dir / "src";
    writeText(srcDir / "models/rigged.gltf", buildTwoSkinGltf(buildSkinnedGltf()));

    cook::CookOptions opts{};
    opts.sourceRoot = srcDir;
    opts.outputCacheRoot = tmp.dir / "cache";
    const cook::CookSummary summary = cook::AssetCooker::execute(opts);
    for (const std::string& err : summary.errors) {
        std::printf("  cook error: %s\n", err.c_str());
    }
    REQUIRE(summary.success);

    assets::AssetDatabase db(srcDir, tmp.dir / "cache");
    REQUIRE(db.scan(false));
    const AnimationEntries entries = animationEntriesOf(db.cookCache());

    // Two skins -> two skeletons, and two clips per animation.
    CHECK(entries.skeletons.size() == 2u);
    CHECK(entries.clips.size() == 4u);

    // The cook cache indexes logical paths one-to-one, so a shared path would
    // silently drop all but the last clip. Every entry must be findable by its
    // own path, and every path distinct.
    std::set<std::string> paths;
    for (const assets::CookCacheEntry& clip : entries.clips) {
        CHECK(!clip.logicalPath.empty());
        paths.insert(clip.logicalPath);
        const assets::CookCacheEntry* byPath = db.cookCache().findByLogicalPath(clip.logicalPath);
        REQUIRE(byPath != nullptr);
        CHECK(byPath->guid == clip.guid);
    }
    CHECK(paths.size() == entries.clips.size());

    // Loading each clip by path resolves to that clip, not a sibling's.
    assets::AssetSystem sys = makeAssetSystem();
    REQUIRE(sys.setCookCacheRoot(tmp.dir / "cache"));
    for (const assets::CookCacheEntry& clip : entries.clips) {
        assets::ClipHandle h = sys.loadClip(clip.logicalPath);
        if (h.isFailed()) {
            std::printf("  clip load error for %s: %s\n", clip.logicalPath.c_str(),
                        h.error().c_str());
        }
        REQUIRE(!h.isFailed());
        CHECK(h.guid() == clip.guid);
    }
}

TEST_CASE("R5-01: cooked animation identities do not depend on the checkout path")
{
    // The same source tree cooked from two different absolute roots must produce
    // the same GUIDs and logical paths; otherwise a shared cache or pak cannot be
    // reproduced from another checkout.
    ScopedTempDir tmp("identity");
    const std::filesystem::path srcA = tmp.dir / "checkout_a" / "src";
    const std::filesystem::path srcB = tmp.dir / "elsewhere" / "checkout_b" / "src";
    writeText(srcA / "models/rigged.gltf", buildSkinnedGltf());
    writeText(srcB / "models/rigged.gltf", buildSkinnedGltf());

    cook::CookOptions a{};
    a.sourceRoot = srcA;
    a.outputCacheRoot = tmp.dir / "cache_a";
    REQUIRE(cook::AssetCooker::execute(a).success);

    cook::CookOptions b{};
    b.sourceRoot = srcB;
    b.outputCacheRoot = tmp.dir / "cache_b";
    REQUIRE(cook::AssetCooker::execute(b).success);

    assets::AssetDatabase dbA(srcA, tmp.dir / "cache_a");
    REQUIRE(dbA.scan(false));
    assets::AssetDatabase dbB(srcB, tmp.dir / "cache_b");
    REQUIRE(dbB.scan(false));
    const AnimationEntries ea = animationEntriesOf(dbA.cookCache());
    const AnimationEntries eb = animationEntriesOf(dbB.cookCache());
    REQUIRE(ea.skeletons.size() == eb.skeletons.size());
    REQUIRE(ea.clips.size() == eb.clips.size());

    for (std::size_t i = 0; i < ea.skeletons.size(); ++i) {
        CHECK(ea.skeletons[i].guid == eb.skeletons[i].guid);
        CHECK(ea.skeletons[i].logicalPath == eb.skeletons[i].logicalPath);
    }
    for (std::size_t i = 0; i < ea.clips.size(); ++i) {
        CHECK(ea.clips[i].guid == eb.clips[i].guid);
        CHECK(ea.clips[i].logicalPath == eb.clips[i].logicalPath);
    }
}

TEST_CASE("R5-01: reverting a scene restores its animation artifacts, not the newer ones")
{
    // Cook A, then cook an edit B, then revert to A. The blob fast path restores
    // the scene; the animation sub-assets must come back with it rather than
    // staying at B's version.
    ScopedTempDir tmp("revert");
    const std::filesystem::path srcDir = tmp.dir / "src";
    const std::filesystem::path cacheDir = tmp.dir / "cache";
    const std::string original = buildSkinnedGltf();
    writeText(srcDir / "models/rigged.gltf", original);

    cook::CookOptions opts{};
    opts.sourceRoot = srcDir;
    opts.outputCacheRoot = cacheDir;
    REQUIRE(cook::AssetCooker::execute(opts).success);

    assets::AssetDatabase dbA(srcDir, cacheDir);
    REQUIRE(dbA.scan(false));
    const AnimationEntries entriesA = animationEntriesOf(dbA.cookCache());
    REQUIRE(!entriesA.clips.empty());
    const assets::CookCacheEntry waveA = *clipNamed(entriesA, cacheDir, "wave");
    const std::vector<std::uint8_t> bytesA = readEntry(cacheDir, waveA);

    // Edit B: rename the animation, so B's clip is observably different.
    std::string edited = original;
    const std::string waveName = "\"name\": \"wave\"";
    const std::size_t at = edited.find(waveName);
    REQUIRE(at != std::string::npos);
    edited.replace(at, waveName.size(), "\"name\": \"wave_b\"");
    writeText(srcDir / "models/rigged.gltf", edited);
    cook::CookOptions optsB{};
    optsB.sourceRoot = srcDir;
    optsB.outputCacheRoot = cacheDir;
    REQUIRE(cook::AssetCooker::execute(optsB).success);

    // Revert to A: this takes the content-addressed blob restore path.
    writeText(srcDir / "models/rigged.gltf", original);
    const cook::CookSummary revert = cook::AssetCooker::execute(optsB);
    REQUIRE(revert.success);

    assets::AssetDatabase dbBack(srcDir, cacheDir);
    REQUIRE(dbBack.scan(false));
    const AnimationEntries entriesBack = animationEntriesOf(dbBack.cookCache());
    const assets::CookCacheEntry* waveBack = clipNamed(entriesBack, cacheDir, "wave");
    REQUIRE(waveBack != nullptr);
    // The restored clip is A's, byte for byte, and B's clip is gone.
    CHECK(waveBack->guid == waveA.guid);
    CHECK(readEntry(cacheDir, *waveBack) == bytesA);
    CHECK(clipNamed(entriesBack, cacheDir, "wave_b") == nullptr);
}

TEST_CASE("R5-01: a clip requested before its skeleton is decoded still finishes loading")
{
    // The clip's skeleton decodes on the worker pool. When the clip is drained
    // on the main thread before the skeleton is ready, the finalizer must
    // reschedule itself and eventually publish the clip; a self-reference that
    // dies with the worker would strand the clip in LoadingCpu forever.
    ScopedTempDir tmp("deferred");
    const std::filesystem::path srcDir = tmp.dir / "src";
    const std::filesystem::path cacheDir = tmp.dir / "cache";
    writeText(srcDir / "models/rigged.gltf", buildSkinnedGltf());

    cook::CookOptions opts{};
    opts.sourceRoot = srcDir;
    opts.outputCacheRoot = cacheDir;
    REQUIRE(cook::AssetCooker::execute(opts).success);

    assets::AssetDatabase db(srcDir, cacheDir);
    REQUIRE(db.scan(false));
    const AnimationEntries entries = animationEntriesOf(db.cookCache());
    REQUIRE(!entries.skeletons.empty());
    REQUIRE(!entries.clips.empty());

    assets::AssetSystem sys = makeAssetSystem();
    REQUIRE(sys.setCookCacheRoot(cacheDir));

    // Request both without waiting, then drain the main-thread queue repeatedly
    // while the workers run, which is what a real frame loop does.
    assets::ClipHandle clip = sys.requestClipAsync(entries.clips[0].guid);
    REQUIRE(clip.valid());

    bool ready = false;
    for (int frame = 0; frame < 4000 && !ready; ++frame) {
        sys.processMainThreadQueue();
        ready = clip.isReady() || clip.isFailed();
        if (!ready) {
            std::this_thread::sleep_for(std::chrono::microseconds(250));
        }
    }
    // Whatever the interleaving, the clip must reach a terminal state rather
    // than sitting in LoadingCpu.
    CHECK(!clip.isPending());
    if (clip.isFailed()) {
        std::printf("  clip error: %s\n", clip.error().c_str());
    }
    CHECK(clip.isReady());
    CHECK(clip.get() != nullptr);
}
