// fuzz/fuzz_shader_source.cpp (M1-19, rewritten for M4-07)
//
// The runtime still preprocesses the engine's own GLSL (ShaderSystem: built-in
// renderer shaders and their hot reload), so its `#include` expansion is an
// input surface: an engine shader directory edited on disk reaches it. This
// harness feeds arbitrary source text through ShaderPreprocessor::preprocessSource
// with includes resolved against a scratch AssetRoot that contains a nested
// include, a self-including file, and a file outside the root.
//
// Properties checked: no crash or sanitizer report; on success the output never
// exceeds the documented cap; and the escape and cycle files are always refused.
#include "core/asset_path.h"
#include "render/shader_system.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

#include <unistd.h>

namespace
{

void writeText(const std::filesystem::path& p, const std::string& text)
{
    std::filesystem::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << text;
}

const std::filesystem::path& scratchRoot()
{
    static const std::filesystem::path s_root = [] {
        const std::filesystem::path base = std::filesystem::temp_directory_path() /
                                           ("ge_fuzz_shader_" + std::to_string(::getpid()));
        const std::filesystem::path root = base / "root";
        writeText(root / "common/math.glsl", "float sq(float x) { return x * x; }\n");
        writeText(root / "common/lighting.glsl",
                  "#include \"math.glsl\"\nfloat lit(float x) { return sq(x); }\n");
        writeText(root / "loop.glsl", "#include \"loop.glsl\"\n");
        writeText(base / "outside.glsl", "float secret;\n");
        ge::AssetRoot::set(root);
        return root;
    }();
    return s_root;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size)
{
    scratchRoot();
    if (size > 2u * ge::render::ShaderPreprocessor::kMaxSourceBytes) {
        return 0;
    }
    const std::string source(reinterpret_cast<const char*>(data), size);
    ge::render::ShaderPermutationSet perms;
    if (size > 0u && (data[0] & 1u) != 0u) {
        perms.setDefine("ALPHA_MASK", "1");
    }
    try {
        const auto out =
            ge::render::ShaderPreprocessor::preprocessSource(source, "fuzz/input.frag", perms);
        // An accepted shader always stays within the cap plus the injected
        // permutation lines.
        if (out.source.size() > ge::render::ShaderPreprocessor::kMaxSourceBytes + 4096u) {
            __builtin_trap();
        }
    } catch (const std::exception&) {
        // Rejection is the expected outcome for most inputs.
    }

    // Path policy invariants hold no matter what the fuzzer feeds in.
    bool threw = false;
    try {
        (void)ge::render::ShaderPreprocessor::preprocessSource("#include \"../outside.glsl\"\n",
                                                               "fuzz/escape.frag");
    } catch (const std::exception&) {
        threw = true;
    }
    if (!threw) {
        __builtin_trap();
    }
    threw = false;
    try {
        (void)ge::render::ShaderPreprocessor::preprocessSource("#include \"loop.glsl\"\n",
                                                               "fuzz/cycle.frag");
    } catch (const std::exception&) {
        threw = true;
    }
    if (!threw) {
        __builtin_trap();
    }
    return 0;
}
