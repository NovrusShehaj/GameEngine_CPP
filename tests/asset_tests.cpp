// tests/asset_tests.cpp (M1-12, M3-01..M3-03)
#include "assets/asset_system.h"
#include "core/asset_path.h"
#include "rhi/rhi_device.h"
#include "testing_framework.h"

#include <filesystem>
#include <fstream>
#include <string>

using namespace ge;

namespace
{

bool writeTGA(const std::string& relativePath, std::uint16_t width, std::uint16_t height)
{
    std::filesystem::path resolved;
    if (!AssetRoot::resolve(relativePath, resolved)) {
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(resolved.parent_path(), ec);

    std::ofstream file(resolved, std::ios::binary);
    if (!file) {
        return false;
    }

    unsigned char header[18] = {};
    header[2] = 2;
    const auto uw = static_cast<unsigned int>(width);
    const auto uh = static_cast<unsigned int>(height);
    header[12] = static_cast<unsigned char>(uw & 0xFFu);
    header[13] = static_cast<unsigned char>((uw >> 8u) & 0xFFu);
    header[14] = static_cast<unsigned char>(uh & 0xFFu);
    header[15] = static_cast<unsigned char>((uh >> 8u) & 0xFFu);
    header[16] = 32;
    file.write(reinterpret_cast<const char*>(header), sizeof(header));

    const std::size_t pixelCount =
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    for (std::size_t i = 0; i < pixelCount; ++i) {
        unsigned char bgra[4] = {0x11, 0x22, 0x33, 0x44};
        file.write(reinterpret_cast<const char*>(bgra), 4);
    }
    return true;
}

struct ScratchRoot {
    std::filesystem::path path;
    ScratchRoot()
    {
        path = std::filesystem::temp_directory_path() / "ge_asset_tests";
        std::error_code ec;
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
    auto missing = sys.loadTexture("no/such/file.tga");
    CHECK(!missing);
    CHECK(missing.isFailed());
    CHECK(sys.residentTextureCount() == 0);
}

TEST_CASE("texture loads, reference-counts handles, and shares underlying GPU instance")
{
    auto device = rhi::createMockDevice();
    ScratchRoot root;
    assets::AssetSystem sys(*device);
    const std::string path = "test_texture.tga";
    CHECK(writeTGA(path, 4, 4));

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
    const std::string path = "test_texture_expire.tga";
    CHECK(writeTGA(path, 2, 2));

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
