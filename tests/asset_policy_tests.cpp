// tests/asset_policy_tests.cpp (M1-12, M3-01, M4-07)
//
// The M1-12 input-safety policies, at the layer that enforces each one since
// M4-07: path confinement in AssetRoot (runtime), size caps and strict TGA
// validation in the cooker and importers (the only code that reads untrusted
// source files), and the resident-cache budget in the runtime AssetSystem.
#include "assets/asset_system.h"
#include "assets/cooked_formats.h"
#include "core/asset_path.h"
#include "gecook/cooker.h"
#include "importers/tga_decoder.h"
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
    explicit TempRoot(const char* tag = "root")
    {
        path = std::filesystem::temp_directory_path() /
               ("ge_asset_test_" + std::to_string(GE_GETPID()) + "_" + tag);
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

// Cooks `root.path/src` into `root.path/cache`; returns the summary.
cook::CookSummary cookTree(const TempRoot& root)
{
    cook::CookOptions opts;
    opts.sourceRoot = root.path / "src";
    opts.outputCacheRoot = root.path / "cache";
    return cook::AssetCooker::execute(opts);
}

bool anyErrorMentions(const cook::CookSummary& s, const std::string& needle)
{
    for (const std::string& e : s.errors) {
        if (e.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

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

TEST_CASE("an oversized shader source is refused by the cooker (M1-12, M4-07)")
{
    TempRoot root("shader_cap");
    const std::string huge(assets::AssetSystem::kMaxShaderSourceBytes + 1, 'x');
    CHECK(writeFile(root.path / "src/huge.vert", huge));
    const cook::CookSummary s = cookTree(root);
    CHECK(!s.success);
    CHECK(anyErrorMentions(s, "limit"));
}

TEST_CASE("a TGA header that overstates its size is refused (M1-12, M4-07)")
{
    const std::string lying = makeTGA(64, 64, 16);
    TgaImage img;
    std::string err;
    CHECK(!decodeTga(reinterpret_cast<const std::uint8_t*>(lying.data()), lying.size(), img, err));

    TempRoot root("lying_tga");
    CHECK(writeFile(root.path / "src/lying.tga", lying));
    const cook::CookSummary s = cookTree(root);
    CHECK(!s.success);
    CHECK(anyErrorMentions(s, "TGA rejected"));
}

TEST_CASE("a truncated TGA header is refused (M1-12, M4-07)")
{
    const std::string shortTga(4, '\0');
    TgaImage img;
    std::string err;
    CHECK(!decodeTga(reinterpret_cast<const std::uint8_t*>(shortTga.data()), shortTga.size(), img,
                     err));
    TempRoot root("short_tga");
    CHECK(writeFile(root.path / "src/short.tga", shortTga));
    CHECK(!cookTree(root).success);
}

TEST_CASE("the strict TGA decoder refuses unsupported types (M1-12)")
{
    std::string tga = makeTGA(2, 2, 16);
    tga[2] = 10; // RLE: not the strict decoder's variant
    TgaImage img;
    std::string err;
    CHECK(!decodeTga(reinterpret_cast<const std::uint8_t*>(tga.data()), tga.size(), img, err));
    CHECK(!err.empty());
}

TEST_CASE("zero-ref entries do not block new loads under cache budget (M1-12, M4-03)")
{
    auto device = rhi::createMockDevice();
    TempRoot root;
    assets::AssetSystem sys(*device);
    std::vector<std::uint8_t> px(16, 0x11u);
    for (const char* name : {"ok.getex", "ok2.getex"}) {
        const auto tex = assets::buildCookedTextureFromRgba8(
            assets::AssetGuid::fromPathDeterministic(name), name, px.data(), 2, 2, 0u, false, true);
        const auto bytes = tex.serialize();
        CHECK(writeFile(root.path / name, std::string(bytes.begin(), bytes.end())));
    }

    {
        auto first = sys.loadTexture("ok.getex");
        CHECK(static_cast<bool>(first));
        CHECK(sys.residentTextureCount() == 1);
    }

    sys.collectGarbage();
    CHECK(sys.residentTextureCount() == 0);
    auto second = sys.loadTexture("ok2.getex");
    CHECK(static_cast<bool>(second));
    CHECK(sys.residentTextureCount() == 1);
}

TEST_CASE("a valid TGA cooks to an sRGB texture with mipmaps and caches (M1-12, M3-03, M4-07)")
{
    auto device = rhi::createMockDevice();
    TempRoot root("good_tga");
    CHECK(writeFile(root.path / "src/good.tga", makeTGA(4, 4, 64)));
    const cook::CookSummary s = cookTree(root);
    REQUIRE(s.success);

    assets::AssetSystem sys(*device);
    REQUIRE(sys.setCookCacheRoot(root.path / "cache"));
    auto first = sys.loadTexture("good.tga"); // logical source path -> cooked GUID
    CHECK(static_cast<bool>(first));
    if (auto tex = first.get()) {
        CHECK(tex->width() == 4);
        CHECK(tex->height() == 4);
        CHECK(tex->format() == rhi::TextureFormat::SRGB8_ALPHA8 ||
              tex->format() == rhi::TextureFormat::BC7_SRGB);
        CHECK(tex->desc().mipLevels == 3);
    }

    auto second = sys.loadTexture("good.tga");
    CHECK(second == first);
    CHECK(second.get() == first.get());
}
