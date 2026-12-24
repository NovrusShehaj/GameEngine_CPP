// tests/asset_tests.cpp (M1-12, M3-01..M3-03, M4-07)
//
// Since M4-07 the runtime AssetSystem loads cooked binaries only (D-12). These
// tests build cooked `.getex` files directly and check handle reference counting
// and eviction, and check that every source format is refused at runtime.
#include "assets/asset_system.h"
#include "assets/cooked_formats.h"
#include "core/asset_path.h"
#include "importers/wav_import.h"
#include "rhi/rhi_device.h"
#include "testing_framework.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace ge;

namespace
{

bool writeBytes(const std::string& relativePath, const std::vector<std::uint8_t>& bytes)
{
    std::filesystem::path resolved;
    if (!AssetRoot::resolve(relativePath, resolved)) {
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(resolved.parent_path(), ec);
    std::ofstream file(resolved, std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(file);
}

// A cooked RGBA8 texture, exactly what gecook writes for an uncompressed source.
bool writeCookedTexture(const std::string& relativePath, std::uint32_t width, std::uint32_t height)
{
    std::vector<std::uint8_t> rgba(std::size_t{width} * height * 4u, 0x7Fu);
    const auto cooked = assets::buildCookedTextureFromRgba8(
        assets::AssetGuid::fromPathDeterministic(relativePath), relativePath, rgba.data(), width,
        height, 0u, false, true);
    return writeBytes(relativePath, cooked.serialize());
}

std::vector<std::uint8_t> makeTga(std::uint16_t w, std::uint16_t h)
{
    std::vector<std::uint8_t> out(18, 0);
    out[2] = 2;
    out[12] = static_cast<std::uint8_t>(w & 0xFFu);
    out[13] = static_cast<std::uint8_t>(w >> 8u);
    out[14] = static_cast<std::uint8_t>(h & 0xFFu);
    out[15] = static_cast<std::uint8_t>(h >> 8u);
    out[16] = 32;
    out.resize(18u + std::size_t{w} * h * 4u, 0x22u);
    return out;
}

std::vector<std::uint8_t> asBytes(const std::string& s)
{
    return {s.begin(), s.end()};
}

struct ScratchRoot {
    std::filesystem::path path;
    ScratchRoot()
    {
        path = std::filesystem::temp_directory_path() / "ge_asset_tests";
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
        AssetRoot::set(path);
    }
    ~ScratchRoot()
    {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        AssetRoot::set({});
    }
    ScratchRoot(const ScratchRoot&) = delete;
    ScratchRoot& operator=(const ScratchRoot&) = delete;
    ScratchRoot(ScratchRoot&&) = delete;
    ScratchRoot& operator=(ScratchRoot&&) = delete;
};

} // namespace

TEST_CASE("texture load failure produces failed handle and zero resident count")
{
    auto device = rhi::createMockDevice();
    ScratchRoot root;
    assets::AssetSystem sys(*device);
    auto missing = sys.loadTexture("no/such/file.getex");
    CHECK(!missing);
    CHECK(missing.isFailed());
    CHECK(sys.residentTextureCount() == 0);
}

TEST_CASE("texture loads, reference-counts handles, and shares underlying GPU instance")
{
    auto device = rhi::createMockDevice();
    ScratchRoot root;
    assets::AssetSystem sys(*device);
    const std::string path = "test_texture.getex";
    CHECK(writeCookedTexture(path, 4, 4));

    auto first = sys.loadTexture(path);
    CHECK(static_cast<bool>(first));
    CHECK(first.refCount() == 1u);
    CHECK(sys.residentTextureCount() == 1u);

    auto second = sys.loadTexture(path);
    CHECK(second == first);
    CHECK(second.get() == first.get());
    CHECK(first.refCount() == 2u);
    CHECK(sys.residentTextureCount() == 1u);
}

TEST_CASE("collectGarbage evicts zero-ref asset handles deterministically")
{
    auto device = rhi::createMockDevice();
    ScratchRoot root;
    assets::AssetSystem sys(*device);
    const std::string path = "test_texture_expire.getex";
    CHECK(writeCookedTexture(path, 2, 2));

    {
        auto texture = sys.loadTexture(path);
        CHECK(static_cast<bool>(texture));
        CHECK(texture.refCount() == 1u);
        CHECK(sys.residentTextureCount() == 1u);
        CHECK(sys.collectGarbage() == 0u);
        CHECK(sys.residentTextureCount() == 1u);
    }
    CHECK(sys.collectGarbage() == 1u);
    CHECK(sys.residentTextureCount() == 0u);
}

TEST_CASE("shader load failure produces failed handle and zero resident count")
{
    auto device = rhi::createMockDevice();
    ScratchRoot root;
    assets::AssetSystem sys(*device);
    auto missing = sys.loadShader("no/vert.glsl", "no/frag.glsl");
    CHECK(!missing);
    CHECK(missing.isFailed());
    CHECK(sys.residentShaderCount() == 0u);
}

TEST_CASE("m4-07 runtime refuses every source format, valid or not (D-12)")
{
    auto device = rhi::createMockDevice();
    ScratchRoot root;
    assets::AssetSystem sys(*device);
    // Perfectly valid source files that M4-03 used to decode at runtime.
    CHECK(writeBytes("textures/ok.tga", makeTga(2, 2)));
    CHECK(writeBytes("shaders/ok.vert", asBytes("#version 460 core\nvoid main(){}\n")));
    CHECK(writeBytes("shaders/ok.frag", asBytes("#version 460 core\nvoid main(){}\n")));
    const std::vector<std::int16_t> pcm(64, 100);
    CHECK(writeBytes("audio/ok.wav", assets::encodePcm16ToWav(22050, 1, pcm)));
    CHECK(writeBytes("models/ok.gltf",
                     asBytes(R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[]}]})")));

    auto tex = sys.loadTexture("textures/ok.tga");
    CHECK(tex.isFailed());
    CHECK(tex.error().find("not cooked") != std::string::npos);
    auto shd = sys.loadShader("shaders/ok.vert", "shaders/ok.frag");
    CHECK(shd.isFailed());
    CHECK(shd.error().find("not cooked") != std::string::npos);
    auto aud = sys.loadAudio("audio/ok.wav");
    CHECK(aud.isFailed());
    auto scn = sys.loadScene("models/ok.gltf");
    CHECK(scn.isFailed());
    CHECK(scn.error().find("not cooked") != std::string::npos);
    CHECK(sys.residentTextureCount() == 0u);
    CHECK(sys.residentShaderCount() == 0u);
    CHECK(sys.residentAudioCount() == 0u);
    CHECK(sys.residentSceneCount() == 0u);
}
