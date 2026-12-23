// tests/asset_tests.cpp
// Asset manager behaviour: cache sharing, failure modes, expiry.
//
// Files are written inside an explicit AssetRoot (M1-12). The previous version
// wrote them relative to the process working directory, which is precisely the
// dependency the asset path policy removes.
#include "core/asset_path.h"
#include "mock_gl.h"
#include "resources/asset_manager.h"
#include "testing_framework.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

using namespace ge;

namespace
{

// Writes a minimal uncompressed 32-bit TGA into the active asset root.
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
    header[2] = 2; // uncompressed true-colour
    header[12] = static_cast<unsigned char>(width & 0xFF);
    header[13] = static_cast<unsigned char>((width >> 8) & 0xFF);
    header[14] = static_cast<unsigned char>(height & 0xFF);
    header[15] = static_cast<unsigned char>((height >> 8) & 0xFF);
    header[16] = 32; // bits per pixel
    file.write(reinterpret_cast<const char*>(header), sizeof(header));

    const std::size_t pixelCount =
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    for (std::size_t i = 0; i < pixelCount; ++i) {
        unsigned char bgra[4] = {0x11, 0x22, 0x33, 0x44};
        file.write(reinterpret_cast<const char*>(bgra), 4);
    }
    return true;
}

// Points AssetRoot at a scratch directory for the lifetime of the test.
struct ScratchRoot {
    std::filesystem::path path;
    ScratchRoot(const ScratchRoot&) = delete;
    ScratchRoot& operator=(const ScratchRoot&) = delete;
    ScratchRoot(ScratchRoot&&) = delete;
    ScratchRoot& operator=(ScratchRoot&&) = delete;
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
};

} // namespace

TEST_CASE("texture load failure is deterministic nullptr")
{
    mockgl::install();
    ScratchRoot root;
    AssetManager assets;
    auto missing = assets.loadTexture("no/such/file.tga");
    CHECK(missing == nullptr);
    CHECK(assets.cachedTextureCount() == 0);
}

TEST_CASE("texture loads, caches, and shares instances")
{
    mockgl::install();
    ScratchRoot root;
    AssetManager assets;
    const std::string path = "test_texture.tga";
    CHECK(writeTGA(path, 2, 2));

    auto first = assets.loadTexture(path);
    CHECK(first != nullptr);
    CHECK(assets.cachedTextureCount() == 1);

    auto second = assets.loadTexture(path); // cache hit, same instance
    CHECK(second == first);
    CHECK(assets.cachedTextureCount() == 1); // no duplicate load
}

TEST_CASE("collectExpired drops unreferenced cache entries")
{
    mockgl::install();
    ScratchRoot root;
    AssetManager assets;
    const std::string path = "test_texture_expire.tga";
    CHECK(writeTGA(path, 2, 2));

    {
        auto texture = assets.loadTexture(path);
        CHECK(assets.cachedTextureCount() == 1);
        assets.collectExpired();
        CHECK(assets.cachedTextureCount() == 1); // still referenced
    }
    assets.collectExpired();
    CHECK(assets.cachedTextureCount() == 0); // weak entry dropped
}

TEST_CASE("shader load failure is deterministic nullptr")
{
    mockgl::install();
    ScratchRoot root;
    AssetManager assets;
    auto missing = assets.loadShader("no/vert.glsl", "no/frag.glsl");
    CHECK(missing == nullptr);
    CHECK(assets.cachedShaderCount() == 0);
}
