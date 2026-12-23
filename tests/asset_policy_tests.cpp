// tests/asset_policy_tests.cpp
// Adversarial loader tests for M1-12: path traversal, oversized shader source,
// lying TGA headers, and cache-budget behaviour after expiry.
#include "core/asset_path.h"
#include "mock_gl.h"
#include "resources/asset_manager.h"
#include "testing_framework.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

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

// Writes `bytes` to `path`, creating parent directories.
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

// Builds a TGA header plus `pixelBytes` of BGRA data. The header's declared
// dimensions can be made inconsistent with the payload on purpose.
std::string makeTGA(std::uint16_t width, std::uint16_t height, std::size_t pixelBytes)
{
    std::string out(18, '\0');
    out[2] = 2; // uncompressed true-colour
    out[12] = static_cast<char>(width & 0xFF);
    out[13] = static_cast<char>((width >> 8) & 0xFF);
    out[14] = static_cast<char>(height & 0xFF);
    out[15] = static_cast<char>((height >> 8) & 0xFF);
    out[16] = 32; // bits per pixel
    out.append(pixelBytes, '\x11');
    return out;
}

struct TempRoot {
    std::filesystem::path path;
    TempRoot(const TempRoot&) = delete;
    TempRoot& operator=(const TempRoot&) = delete;
    TempRoot(TempRoot&&) = delete;
    TempRoot& operator=(TempRoot&&) = delete;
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
    mockgl::install();
    TempRoot root;
    AssetManager assets;

    // One byte over the cap.
    const std::string huge(AssetManager::kMaxShaderSourceBytes + 1, 'x');
    CHECK(writeFile(root.path / "huge.vert", huge));
    CHECK(writeFile(root.path / "small.frag", "void main(){}"));

    auto shader = assets.loadShader("huge.vert", "small.frag");
    CHECK(shader == nullptr);
    CHECK(assets.cachedShaderCount() == 0);
}

TEST_CASE("a TGA header that overstates its size is refused (M1-12)")
{
    mockgl::install();
    TempRoot root;
    AssetManager assets;

    // Header claims 64x64 (16 KiB of pixels) but only 16 bytes are present.
    CHECK(writeFile(root.path / "lying.tga", makeTGA(64, 64, 16)));

    auto texture = assets.loadTexture("lying.tga");
    CHECK(texture == nullptr);
    CHECK(assets.cachedTextureCount() == 0);
}

TEST_CASE("a truncated TGA header is refused (M1-12)")
{
    mockgl::install();
    TempRoot root;
    AssetManager assets;
    CHECK(writeFile(root.path / "short.tga", std::string(4, '\0')));
    CHECK(assets.loadTexture("short.tga") == nullptr);
}

TEST_CASE("a TGA with an unsupported type is refused (M1-12)")
{
    mockgl::install();
    TempRoot root;
    AssetManager assets;

    std::string tga = makeTGA(2, 2, 16);
    tga[2] = 10; // RLE true-colour, which is not supported
    CHECK(writeFile(root.path / "rle.tga", tga));
    CHECK(assets.loadTexture("rle.tga") == nullptr);
}

// The cache must purge expired entries on a miss instead of counting them
// toward the budget. The previous code refused a load while holding only dead
// entries.
TEST_CASE("expired entries do not consume the cache budget (M1-12)")
{
    mockgl::install();
    TempRoot root;
    AssetManager assets;
    CHECK(writeFile(root.path / "ok.tga", makeTGA(2, 2, 16)));

    {
        auto first = assets.loadTexture("ok.tga");
        CHECK(first != nullptr);
        CHECK(assets.cachedTextureCount() == 1);
    } // reference dropped: the entry is now expired

    CHECK(assets.cachedTextureCount() == 1); // still present until purged

    // A fresh load must succeed and reuse the budget, purging the dead entry.
    auto second = assets.loadTexture("ok.tga");
    CHECK(second != nullptr);
    CHECK(assets.cachedTextureCount() == 1);
}

TEST_CASE("a valid TGA loads and caches (M1-12)")
{
    mockgl::install();
    TempRoot root;
    AssetManager assets;
    CHECK(writeFile(root.path / "good.tga", makeTGA(2, 2, 16)));

    auto first = assets.loadTexture("good.tga");
    CHECK(first != nullptr);
    if (first != nullptr) {
        CHECK(first->width() == 2);
        CHECK(first->height() == 2);
    }

    auto second = assets.loadTexture("good.tga");
    CHECK(second == first); // same cached instance
}
