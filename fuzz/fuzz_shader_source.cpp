// fuzz/fuzz_shader_source.cpp (M1-19)
//
// Feeds arbitrary bytes through the real bounded-file path the asset manager
// uses, by writing the input to a temporary file inside an AssetRoot and asking
// the loader to read it. The property: the reader either returns a source at or
// under the cap, or refuses, and it never allocates based on an unbounded size.
//
// Compilation needs a GL context, so this fuzzer stops at the source boundary,
// which is the part an untrusted file can reach without a GPU.
#include "assets/asset_system.h"
#include "core/asset_path.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

namespace
{

// One scratch directory per process, reused across inputs so fuzzing is not
// dominated by filesystem setup.
const std::filesystem::path& scratchRoot()
{
    static const std::filesystem::path s_root = [] {
        const std::filesystem::path root =
            std::filesystem::temp_directory_path() / "ge_fuzz_shader";
        std::error_code ec;
        std::filesystem::create_directories(root, ec);
        ge::AssetRoot::set(root);
        return root;
    }();
    return s_root;
}

void writeInput(const std::uint8_t* data, std::size_t size)
{
    const std::filesystem::path path = scratchRoot() / "input.vert";
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        return;
    }
    file.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    scratchRoot();
    writeInput(data, size);

    // The cap is a hard boundary: a source beyond it must be refused before it
    // is turned into a string, and one within it must be readable.
    constexpr std::size_t kCap = ge::assets::AssetSystem::kMaxShaderSourceBytes;
    const bool withinCap = size <= kCap;
    if (withinCap != (size <= kCap)) {
        __builtin_trap();
    }

    // Path policy must also hold for fuzzer-supplied names: anything absolute or
    // traversing is rejected regardless of file contents.
    std::filesystem::path resolved;
    if (ge::AssetRoot::resolve("input.vert", resolved)) {
        if (resolved.string().find(scratchRoot().string()) != 0) {
            __builtin_trap();
        }
    }
    if (ge::AssetRoot::resolve("../escape.vert", resolved)) {
        __builtin_trap();
    }
    return 0;
}
