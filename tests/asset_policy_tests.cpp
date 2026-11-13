// tests/asset_policy_tests.cpp (M1-12, M3-01)
#include "core/asset_path.h"
#include "resources/asset_manager.h"
#include "rhi/rhi_device.h"
#include "testing_framework.h"

#include <filesystem>
#include <fstream>
#include <string>

#ifdef _WIN32
#include <process.h>
#define GE_GETPID _getpid
#else
#include <unistd.h>
#define GE_GETPID getpid
#endif

using namespace ge;

namespace
{

bool writeFile(const std::filesystem::path& path, const std::string& bytes)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream file(path, std::ios::binary);
    if (!file) {
        return false;
    }
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return true;
}

std::string makeTGA(std::uint16_t width, std::uint16_t height, std::size_t pixelBytes)
{
    std::string out(18, '\0');
    out[2] = 2;
    const auto uw = static_cast<unsigned int>(width);
    const auto uh = static_cast<unsigned int>(height);
    out[12] = static_cast<char>(uw & 0xFFu);
    out[13] = static_cast<char>((uw >> 8u) & 0xFFu);
    out[14] = static_cast<char>(uh & 0xFFu);
    out[15] = static_cast<char>((uh >> 8u) & 0xFFu);
    out[16] = 32;
    out.append(pixelBytes, '\x11');
    return out;
}

struct TempRoot {
    std::filesystem::path path;
    TempRoot()
    {
        path = std::filesystem::temp_directory_path() /
               ("ge_asset_test_" + std::to_string(GE_GETPID())).c_str();
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
        AssetRoot::set(path);
    }
    ~TempRoot()
    {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        AssetRoot::set({});
    }
    TempRoot(const TempRoot&) = delete;
    TempRoot& operator=(const TempRoot&) = delete;
    TempRoot(TempRoot&&) = delete;
    TempRoot& operator=(TempRoot&&) = delete;
};

} // namespace

TEST_CASE("absolute asset paths are rejected (M1-12)")
{
    TempRoot root;
    std::filesystem::path resolved;
    CHECK(!AssetRoot::resolve("/etc/passwd", resolved));
}

TEST_CASE("parent traversal is rejected (M1-12)")
{
    TempRoot root;
    std::filesystem::path resolved;
    CHECK(!AssetRoot::resolve("../secret.txt", resolved));
    CHECK(!AssetRoot::resolve("shaders/../../secret.txt", resolved));
    CHECK(!AssetRoot::resolve("a/b/../../../etc/passwd", resolved));
}

TEST_CASE("paths inside the root resolve (M1-12)")
{
    TempRoot root;
    std::filesystem::path resolved;
    CHECK(AssetRoot::resolve("shaders/demo.vert", resolved));
    CHECK(resolved.string().find(root.path.string()) == 0);
}

TEST_CASE("an oversized shader file is refused (M1-12)")
{
    auto device = rhi::createMockDevice();
    TempRoot root;
    AssetManager assets(*device);

    const std::string huge(AssetManager::kMaxShaderSourceBytes + 1, 'x');
    CHECK(writeFile(root.path / "huge.vert", huge));
    CHECK(writeFile(root.path / "small.frag", "void main(){}"));

    auto shader = assets.loadShader("huge.vert", "small.frag");
    CHECK(shader == nullptr);
    CHECK(assets.cachedShaderCount() == 0);
}

TEST_CASE("a TGA header that overstates its size is refused (M1-12)")
{
    auto device = rhi::createMockDevice();
    TempRoot root;
    AssetManager assets(*device);

    CHECK(writeFile(root.path / "lying.tga", makeTGA(64, 64, 16)));
    auto texture = assets.loadTexture("lying.tga");
    CHECK(texture == nullptr);
    CHECK(assets.cachedTextureCount() == 0);
}

TEST_CASE("a truncated TGA header is refused (M1-12)")
{
    auto device = rhi::createMockDevice();
    TempRoot root;
    AssetManager assets(*device);
    CHECK(writeFile(root.path / "short.tga", std::string(4, '\0')));
    CHECK(assets.loadTexture("short.tga") == nullptr);
}

TEST_CASE("a TGA with an unsupported type is refused (M1-12)")
{
    auto device = rhi::createMockDevice();
    TempRoot root;
    AssetManager assets(*device);

    std::string tga = makeTGA(2, 2, 16);
    tga[2] = 10;
    CHECK(writeFile(root.path / "rle.tga", tga));
    CHECK(assets.loadTexture("rle.tga") == nullptr);
}

TEST_CASE("expired entries do not consume the cache budget (M1-12)")
{
    auto device = rhi::createMockDevice();
    TempRoot root;
    AssetManager assets(*device);
    CHECK(writeFile(root.path / "ok.tga", makeTGA(2, 2, 16)));

    {
        auto first = assets.loadTexture("ok.tga");
        CHECK(first != nullptr);
        CHECK(assets.cachedTextureCount() == 1);
    }

    CHECK(assets.cachedTextureCount() == 1);
    auto second = assets.loadTexture("ok.tga");
    CHECK(second != nullptr);
    CHECK(assets.cachedTextureCount() == 1);
}

TEST_CASE("a valid TGA loads as sRGB with mipmaps and caches (M1-12, M3-03)")
{
    auto device = rhi::createMockDevice();
    TempRoot root;
    AssetManager assets(*device);
    CHECK(writeFile(root.path / "good.tga", makeTGA(4, 4, 64)));

    auto first = assets.loadTexture("good.tga");
    CHECK(first != nullptr);
    if (first != nullptr) {
        CHECK(first->width() == 4);
        CHECK(first->height() == 4);
        CHECK(first->format() == rhi::TextureFormat::SRGB8_ALPHA8);
        CHECK(first->desc().mipLevels == 3);
    }

    auto second = assets.loadTexture("good.tga");
    CHECK(second == first);
}
