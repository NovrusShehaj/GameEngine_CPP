// tests/m4_runtime_asset_system_tests.cpp
// M4-03 Runtime Asset System Verification Suite:
//  1) AssetHandle<T> reference counting, copy/move semantics, and zero-ref eviction
//  2) PakArchive (.gepak) deterministic build, concurrent JobSystem reads, overlay
//     mount priority (CookCache > PatchPak > BasePak), and corruption rejection
//  3) Asynchronous JobSystem worker CPU decode (`workerCpuDecodeCount`) decoupled
//     from main-thread `processMainThreadQueue` GPU finalization (`mainThreadGpuFinalizeCount`)
//  4) Live hot reload from cook cache (`pollHotReload`) with in-place Material
//     texture propagation, corrupted-file resilience, and < 2 s turnaround

#include "assets/asset_system.h"
#include "assets/pak_archive.h"
#include "gecook/cooker.h"
#include "importers/wav_import.h"
#include "testing_framework.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <process.h>
#define GE_M403_PID _getpid()
#else
#include <unistd.h>
#define GE_M403_PID getpid()
#endif

using namespace ge;

namespace
{

struct ScopedTempDir {
    std::filesystem::path dir;

    explicit ScopedTempDir(const std::string& name)
    {
        dir = std::filesystem::temp_directory_path() /
              ("ge_m403_" + name + "_" + std::to_string(GE_M403_PID));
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

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
void writeText(const std::filesystem::path& p, std::string_view text)
{
    std::error_code ec;
    if (p.has_parent_path()) {
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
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

std::vector<std::uint8_t> readBinary(const std::filesystem::path& p)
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
    std::vector<std::uint8_t> out(static_cast<std::size_t>(sz));
    in.read(reinterpret_cast<char*>(out.data()), sz);
    return out;
}

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
void writeTgaSolid(const std::filesystem::path& p, std::uint16_t w, std::uint16_t h, std::uint8_t r,
                   std::uint8_t g, std::uint8_t b)
{
    std::vector<std::uint8_t> bytes(18u + static_cast<std::size_t>(w) * h * 4u, 0u);
    bytes[2] = 2u;
    bytes[12] = static_cast<std::uint8_t>(w & 0xFFu);
    bytes[13] = static_cast<std::uint8_t>((static_cast<unsigned int>(w) >> 8u) & 0xFFu);
    bytes[14] = static_cast<std::uint8_t>(h & 0xFFu);
    bytes[15] = static_cast<std::uint8_t>((static_cast<unsigned int>(h) >> 8u) & 0xFFu);
    bytes[16] = 32u;
    for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h; ++i) {
        bytes[18u + i * 4u + 0u] = b;
        bytes[18u + i * 4u + 1u] = g;
        bytes[18u + i * 4u + 2u] = r;
        bytes[18u + i * 4u + 3u] = 255u;
    }
    writeBinary(p, bytes);
}

#endif
void writeTestWav(const std::filesystem::path& p, float frequencyHz, std::uint32_t sampleCount)
{
    std::vector<std::int16_t> pcm(sampleCount);
    for (std::uint32_t i = 0; i < sampleCount; ++i) {
        const float t = static_cast<float>(i) / 44100.0f;
        pcm[i] = static_cast<std::int16_t>(
            std::lround(std::sin(2.0f * std::numbers::pi_v<float> * frequencyHz * t) * 14000.0f));
    }
    writeBinary(p, assets::encodePcm16ToWav(44100, 1, pcm));
}

} // namespace

TEST_CASE("M4-03: AssetHandle reference counting, copy/move semantics, and zero-ref GC")
{
    ScopedTempDir tmp("handle_refcount");
    const auto srcDir = tmp.dir / "src";
    const auto cacheDir = tmp.dir / "cache";

    writeTestWav(srcDir / "sfx/beep.wav", 440.0f, 2205);
    writeTestWav(srcDir / "sfx/boop.wav", 880.0f, 2205);

    cook::CookOptions cookOpts{};
    cookOpts.sourceRoot = srcDir;
    cookOpts.outputCacheRoot = cacheDir;
    REQUIRE(cook::AssetCooker::execute(cookOpts).success);

    JobSystem jobs(2);
#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
    auto mockDev = rhi::createMockDevice();
    assets::AssetSystem sys(*mockDev, &jobs);
#else
    assets::AssetSystem sys(&jobs);
#endif
    REQUIRE(sys.setCookCacheRoot(cacheDir));

    assets::AudioHandle h1 = sys.loadAudio("sfx/beep.wav");
    REQUIRE(static_cast<bool>(h1));
    CHECK(h1.refCount() == 1u);
    CHECK(sys.residentAudioCount() == 1u);

    {
        assets::AudioHandle hCopy = h1; // copy increments refcount
        CHECK(h1.refCount() == 2u);
        CHECK(hCopy.refCount() == 2u);

        assets::AudioHandle hMoved = std::move(hCopy); // move preserves refcount
        CHECK(!hCopy.valid()); // NOLINT(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
        CHECK(h1.refCount() == 2u);
        CHECK(hMoved.refCount() == 2u);

        assets::AudioHandle hOther = sys.loadAudio("sfx/boop.wav");
        CHECK(static_cast<bool>(hOther));
        CHECK(sys.residentAudioCount() == 2u);
    }

    // `hMoved` and `hOther` went out of scope: `beep.wav` has refCount 1, `boop.wav` has refCount 0
    CHECK(h1.refCount() == 1u);
    CHECK(sys.collectGarbage() == 1u);
    CHECK(sys.residentAudioCount() == 1u);

    h1.reset();
    CHECK(sys.collectGarbage() == 1u);
    CHECK(sys.residentAudioCount() == 0u);
}

TEST_CASE("M4-03: PakArchive deterministic .gepak build, concurrent JobSystem reads, overlays & "
          "corruption checks")
{
    ScopedTempDir tmp("pak_archive");
    const auto srcV1 = tmp.dir / "src_v1";
    const auto cacheV1 = tmp.dir / "cache_v1";
    const auto pakV1A = tmp.dir / "base_a.gepak";
    const auto pakV1B = tmp.dir / "base_b.gepak";

    for (int i = 0; i < 8; ++i) {
        writeTestWav(srcV1 / ("sfx/clip_" + std::to_string(i) + ".wav"),
                     220.0f + 55.0f * static_cast<float>(i),
                     1000u + static_cast<std::uint32_t>(i) * 100u);
    }

    cook::CookOptions opts1{};
    opts1.sourceRoot = srcV1;
    opts1.outputCacheRoot = cacheV1;
    opts1.outputPakPath = pakV1A;
    const auto sum1 = cook::AssetCooker::execute(opts1);
    REQUIRE(sum1.success);
    CHECK(sum1.packedAssets == 8u);

    // Independent build produces byte-for-bit identical `.gepak`
    std::size_t packedB = 0;
    REQUIRE(assets::PakArchiveWriter::buildFromCookCache(cacheV1, pakV1B, &packedB));
    CHECK(packedB == 8u);
    const auto pakBytesA = readBinary(pakV1A);
    const auto pakBytesB = readBinary(pakV1B);
    REQUIRE(!pakBytesA.empty());
    CHECK(pakBytesA == pakBytesB);

    // Concurrent reads across JobSystem worker threads from a single file-backed PakArchive
    assets::PakArchive archive;
    REQUIRE(archive.openFromFile(pakV1A));
    CHECK(archive.entryCount() == 8u);

    JobSystem jobs(4);
    std::atomic<std::uint32_t> concurrentSuccess{0};
    jobs.parallelFor(64, 2, [&](std::size_t begin, std::size_t end) {
        for (std::size_t idx = begin; idx < end; ++idx) {
            const std::string logical = "sfx/clip_" + std::to_string(idx % 8u) + ".wav";
            std::vector<std::uint8_t> entryBytes;
            if (archive.readEntryBytesByPath(logical, entryBytes)) {
                assets::CookedAudioData aud{};
                if (assets::CookedAudioData::deserialize(entryBytes, aud) &&
                    aud.frameCount() == 1000u + (idx % 8u) * 100u) {
                    concurrentSuccess.fetch_add(1u, std::memory_order_relaxed);
                }
            }
        }
    });
    CHECK(concurrentSuccess.load() == 64u);

    // Overlay mount order: PatchPak overrides BasePak for matching GUID/path!
    const auto srcPatch = tmp.dir / "src_patch";
    const auto cachePatch = tmp.dir / "cache_patch";
    const auto pakPatch = tmp.dir / "patch_v2.gepak";
    writeTestWav(srcPatch / "sfx/clip_0.wav", 660.0f, 4410u); // 4410 frames vs 1000 in v1
    cook::CookOptions patchOpts{};
    patchOpts.sourceRoot = srcPatch;
    patchOpts.outputCacheRoot = cachePatch;
    patchOpts.outputPakPath = pakPatch;
    REQUIRE(cook::AssetCooker::execute(patchOpts).success);

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
    auto mockDev = rhi::createMockDevice();
    assets::AssetSystem sys(*mockDev, &jobs);
#else
    assets::AssetSystem sys(&jobs);
#endif
    REQUIRE(sys.mountPak(pakV1A));
    REQUIRE(sys.mountPak(pakPatch));
    CHECK(sys.mountedPakCount() == 2u);

    auto patchedClip0 = sys.loadAudio("sfx/clip_0.wav");
    auto baseClip3 = sys.loadAudio("sfx/clip_3.wav");
    const auto pc0 = patchedClip0.get();
    const auto bc3 = baseClip3.get();
    REQUIRE(pc0 != nullptr);
    REQUIRE(bc3 != nullptr);
    if (!pc0 || !bc3) {
        return;
    }
    CHECK(pc0->frameCount() == 4410u); // Served from patch_v2.gepak!
    CHECK(bc3->frameCount() == 1300u); // Served from base_a.gepak!

    // Corrupting 1 bit in TOC and 1 bit in payload must both be rejected deterministically
    auto badToc = pakBytesA;
    badToc.back() ^= 0x01u;
    assets::PakArchive rejectedToc;
    CHECK(!rejectedToc.openFromMemory(badToc));

    const auto* clip0Info = archive.findByLogicalPath("sfx/clip_0.wav");
    REQUIRE(clip0Info != nullptr);
    if (clip0Info != nullptr) {
        auto badPayload = pakBytesA;
        badPayload[static_cast<std::size_t>(clip0Info->dataOffset) + 12u] ^= 0x80u;
        assets::PakArchive corruptPayloadPak;
        REQUIRE(corruptPayloadPak.openFromMemory(badPayload));
        std::vector<std::uint8_t> out;
        CHECK(!corruptPayloadPak.readEntryBytesByPath("sfx/clip_0.wav", out));
    }
}

#if !defined(GE_HEADLESS) || GE_HEADLESS == 0
TEST_CASE(
    "M4-03: Async JobSystem CPU decode + main-thread GPU finalization + live hot reload (< 2 s)")
{
    ScopedTempDir tmp("async_and_hot_reload");
    const auto srcDir = tmp.dir / "src";
    const auto cacheDir = tmp.dir / "cache";
    const auto pakFile = tmp.dir / "bundle.gepak";

    writeText(srcDir / "meshes/quad.obj", "v -1 -1 0\nv 1 -1 0\nv 1 1 0\nv -1 1 0\n"
                                          "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"
                                          "f 1/1 2/2 3/3 4/4\n");
    writeTgaSolid(srcDir / "textures/albedo.tga", 8, 8, 220, 30, 30);
    writeText(srcDir / "shaders/simple.vert",
              "#version 460 core\nlayout(location=0) in vec3 aPos;\nvoid main(){ "
              "gl_Position=vec4(aPos,1.0); }\n");
    writeText(srcDir / "shaders/simple.frag", "#version 460 core\nout vec4 FragColor;\nvoid "
                                              "main(){ FragColor=vec4(1.0,0.0,0.0,1.0); }\n");
    writeText(srcDir / "materials/wall.mat", "name = WallMat\n"
                                             "roughness = 0.7\n"
                                             "base_color_texture = ../textures/albedo.tga\n");

    cook::CookOptions cookOpts{};
    cookOpts.sourceRoot = srcDir;
    cookOpts.outputCacheRoot = cacheDir;
    cookOpts.outputPakPath = pakFile;
    REQUIRE(cook::AssetCooker::execute(cookOpts).success);

    // --- Part A: Prove CPU decode runs on JobSystem workers while GPU upload waits for main thread
    // ---
    JobSystem jobs(3);
    auto mockDev = rhi::createMockDevice();
    assets::AssetSystem pakSys(*mockDev, &jobs);
    REQUIRE(pakSys.mountPak(pakFile));

    auto asyncMesh = pakSys.requestMeshAsync("meshes/quad.obj");
    auto asyncTex = pakSys.requestTextureAsync("textures/albedo.tga");
    auto asyncShd = pakSys.requestShaderAsync("shaders/simple.vert");

    // Wait only for worker CPU jobs WITHOUT draining `processMainThreadQueue()`!
    const auto waitStart = std::chrono::steady_clock::now();
    while (pakSys.pendingGpuFinalizationCount() < 3u &&
           std::chrono::steady_clock::now() - waitStart < std::chrono::seconds(5)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    // Worker threads decoded all 3 assets on CPU; zero GPU finalizations ran yet!
    CHECK(pakSys.workerCpuDecodeCount() >= 3u);
    CHECK(pakSys.mainThreadGpuFinalizeCount() == 0u);
    CHECK(asyncMesh.state() == assets::AssetState::PendingGpu);
    CHECK(asyncTex.state() == assets::AssetState::PendingGpu);
    CHECK(asyncShd.state() == assets::AssetState::PendingGpu);

    // Drain 1 upload per frame on the main thread
    CHECK(pakSys.processMainThreadQueue(1) == 1u);
    CHECK(pakSys.processMainThreadQueue(0) == 2u);
    CHECK(pakSys.mainThreadGpuFinalizeCount() == 3u);
    CHECK(asyncMesh.isReady());
    CHECK(asyncTex.isReady());
    CHECK(asyncShd.isReady());

    // --- Part B: Live Hot Reload from Cook Cache + In-Place Material Propagation (< 2 s) ---
    assets::AssetSystem liveSys(*mockDev, &jobs);
    REQUIRE(liveSys.setCookCacheRoot(cacheDir));

    auto texH = liveSys.loadTexture("textures/albedo.tga");
    auto matH = liveSys.loadMaterial("materials/wall.mat");
    auto shdH = liveSys.loadShader("shaders/simple.vert");
    const auto initialTexPtr = texH.get();
    const auto initialMatPtr = matH.get();
    REQUIRE(initialTexPtr != nullptr);
    REQUIRE(initialMatPtr != nullptr);
    REQUIRE(shdH.get() != nullptr);
    if (!initialTexPtr || !initialMatPtr) {
        return;
    }
    CHECK(texH.revision() == 1u);
    CHECK(matH.revision() == 1u);
    CHECK(initialMatPtr->baseColorTexture == initialTexPtr);

    // Corrupted partial write on disk must be ignored without breaking the live texture
    const auto* texEntry =
        liveSys.loadTexture("textures/albedo.tga").valid()
            ? assets::CookCache(cacheDir).findByLogicalPath("textures/albedo.tga")
            : nullptr;
    (void)texEntry;
    assets::CookCache inspectCache(cacheDir);
    REQUIRE(inspectCache.loadManifest());
    const auto* albedoEntry = inspectCache.findByLogicalPath("textures/albedo.tga");
    REQUIRE(albedoEntry != nullptr);
    if (albedoEntry == nullptr) {
        return;
    }
    const auto cookedTexFile = cacheDir / albedoEntry->cookedRelativePath;
    const auto validBackup = readBinary(cookedTexFile);
    REQUIRE(!validBackup.empty());
    if (validBackup.empty()) {
        return;
    }
    auto corruptBytes = validBackup;
    corruptBytes.back() ^= 0xFFu;
    writeBinary(cookedTexFile, corruptBytes);

    CHECK(liveSys.pollHotReload() == 0u);
    CHECK(texH.get() == initialTexPtr);
    writeBinary(cookedTexFile, validBackup);

    // Edit source texture (16x16 blue) + material roughness, recook incrementally, and hot-reload!
    const auto t0 = std::chrono::steady_clock::now();
    writeTgaSolid(srcDir / "textures/albedo.tga", 16, 16, 25, 60, 240);
    writeText(srcDir / "materials/wall.mat", "name = WallMat\n"
                                             "roughness = 0.15\n"
                                             "base_color_texture = ../textures/albedo.tga\n");

    cook::CookOptions recookOpts{};
    recookOpts.sourceRoot = srcDir;
    recookOpts.outputCacheRoot = cacheDir;
    REQUIRE(cook::AssetCooker::execute(recookOpts).success);

    const std::size_t reloadedCount = liveSys.pollHotReload();
    const double elapsedSeconds =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();

    CHECK(reloadedCount >= 2u);
    CHECK(elapsedSeconds < 2.0); // M4 Exit Gate: texture edit appears in < 2 s!
    CHECK(texH.revision() >= 2u);
    const auto reloadedTexPtr = texH.get();
    const auto reloadedMatPtr = matH.get();
    REQUIRE(reloadedTexPtr != nullptr);
    REQUIRE(reloadedMatPtr != nullptr);
    if (!reloadedTexPtr || !reloadedMatPtr) {
        return;
    }
    CHECK(reloadedTexPtr != initialTexPtr);
    CHECK(reloadedTexPtr->width() == 16u);
    // Live Material instance was updated in place with both new scalar roughness AND new texture!
    CHECK(std::abs(reloadedMatPtr->roughnessFactor - 0.15f) < 1e-5f);
    CHECK(reloadedMatPtr->baseColorTexture == reloadedTexPtr);
}

// Regression (found by the M4-05 editor hot-reload gate): a renderer holds only
// MaterialHandles. The material's own texture handles used to die with its GPU
// finalizer, so the texture's ref count fell to zero, pollHotReload skipped it,
// and a texture edit never reached the screen. The Part B test above missed it
// because it also held an explicit TextureHandle.
TEST_CASE("M4-03: a texture reached only through a live material hot-reloads into it")
{
    ScopedTempDir tmp("material_only_hot_reload");
    const auto srcDir = tmp.dir / "src";
    const auto cacheDir = tmp.dir / "cache";
    writeTgaSolid(srcDir / "textures/albedo.tga", 8, 8, 30, 220, 40);
    writeText(srcDir / "materials/wall.mat",
              "name = WallMat\nbase_color_texture = ../textures/albedo.tga\n");
    cook::CookOptions opts{};
    opts.sourceRoot = srcDir;
    opts.outputCacheRoot = cacheDir;
    REQUIRE(cook::AssetCooker::execute(opts).success);

    JobSystem jobs(2);
    auto mockDev = rhi::createMockDevice();
    assets::AssetSystem sys(*mockDev, &jobs);
    REQUIRE(sys.setCookCacheRoot(cacheDir));
    {
        auto matH = sys.loadMaterial("materials/wall.mat"); // the only handle held
        REQUIRE(matH.isReady());
        const auto initialMat = matH.get();
        REQUIRE(initialMat != nullptr);
        const auto initialTex = initialMat->baseColorTexture;
        REQUIRE(initialTex != nullptr);
        CHECK(initialTex->width() == 8u);

        writeTgaSolid(srcDir / "textures/albedo.tga", 16, 16, 25, 60, 240);
        REQUIRE(cook::AssetCooker::execute(opts).success);
        CHECK(sys.pollHotReload() >= 1u);
        const auto reloadedMat = matH.get();
        REQUIRE(reloadedMat != nullptr);
        const auto reloadedTex = reloadedMat->baseColorTexture;
        REQUIRE(reloadedTex != nullptr);
        CHECK(reloadedTex != initialTex);
        CHECK(reloadedTex->width() == 16u);

        // The material keeps its texture resident while the material is alive.
        CHECK(sys.collectGarbage() == 0u);
        CHECK(sys.residentTextureCount() == 1u);
    }
    // Dropping the material frees it and its texture in one collection.
    CHECK(sys.collectGarbage() == 2u);
    CHECK(sys.residentMaterialCount() == 0u);
    CHECK(sys.residentTextureCount() == 0u);
}
#endif
