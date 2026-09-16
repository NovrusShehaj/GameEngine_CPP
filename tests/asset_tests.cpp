// tests/asset_tests.cpp (PR-12/20)
#include "testing_framework.h"
#include "resources/asset_manager.h"
#include "mock_gl.h"

#include <cstdio>
#include <fstream>

using namespace ge;

namespace {
// Writes a minimal uncompressed 32-bit TGA (18-byte header + pixels).
bool writeTGA(const std::string& path, std::uint16_t width, std::uint16_t height,
              std::uint32_t rgba) {
    std::ofstream file(path, std::ios::binary);
    if (!file) {
        return false;
    }
    unsigned char header[18] = {};
    header[2] = 2; // uncompressed true-color
    header[12] = static_cast<unsigned char>(width & 0xFF);
    header[13] = static_cast<unsigned char>((width >> 8) & 0xFF);
    header[14] = static_cast<unsigned char>(height & 0xFF);
    header[15] = static_cast<unsigned char>((height >> 8) & 0xFF);
    header[16] = 32; // bpp
    file.write(reinterpret_cast<const char*>(header), sizeof(header));
    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(width) * height; ++i) {
        unsigned char bgra[4] = {0x11, 0x22, 0x33, 0x44};
        (void)rgba;
        file.write(reinterpret_cast<const char*>(bgra), 4);
    }
    return true;
}
} // namespace

TEST_CASE("texture load failure is deterministic nullptr") {
    mockgl::install();
    AssetManager assets;
    auto missing = assets.loadTexture("no/such/file.tga");
    CHECK(missing == nullptr);
    CHECK(assets.cachedTextureCount() == 0);
}

TEST_CASE("texture loads, caches, and shares instances") {
    mockgl::install();
    AssetManager assets;
    const std::string path = "test_texture.tga";
    CHECK(writeTGA(path, 2, 2, 0xFF00FFFF));

    auto first = assets.loadTexture(path);
    CHECK(first != nullptr);
    CHECK(assets.cachedTextureCount() == 1);

    auto second = assets.loadTexture(path); // cache hit, same instance
    CHECK(second == first);
    CHECK(assets.cachedTextureCount() == 1); // no duplicate load (PR-12)
    std::remove(path.c_str());
}

TEST_CASE("collectExpired drops unreferenced cache entries") {
    mockgl::install();
    AssetManager assets;
    const std::string path = "test_texture_expire.tga";
    CHECK(writeTGA(path, 2, 2, 0));

    {
        auto texture = assets.loadTexture(path);
        CHECK(assets.cachedTextureCount() == 1);
        assets.collectExpired();
        CHECK(assets.cachedTextureCount() == 1); // still referenced
    }
    assets.collectExpired();
    CHECK(assets.cachedTextureCount() == 0); // weak entry dropped
    std::remove(path.c_str());
}

TEST_CASE("shader load failure is deterministic nullptr") {
    mockgl::install();
    AssetManager assets;
    auto missing = assets.loadShader("no/vert.glsl", "no/frag.glsl");
    CHECK(missing == nullptr);
    CHECK(assets.cachedShaderCount() == 0);
}
