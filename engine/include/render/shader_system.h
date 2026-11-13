// engine/include/render/shader_system.h
// M3-02 Shader System:
//  - Recursive #include "..." preprocessing against AssetRoot (cycle-safe,
//    traversal-checked, size-bounded)
//  - Compile-time permutation injection (#define KEY VALUE after #version)
//  - Program Interface reflection cache (uniform locations, UBOs, SSBOs — zero
//    per-draw string lookups)
//  - Compute and graphics shader support
//  - Timestamp-tracked hot reload (swaps program in place on clean recompile;
//    retains last working program on error)
#pragma once

#include "rhi/rhi_device.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ge::render
{

class ShaderPermutationSet
{
public:
    ShaderPermutationSet() = default;

    void setDefine(std::string name, std::string value = "1");
    void setFlag(std::string name, bool enabled);
    void setInt(std::string name, int value);

    bool empty() const noexcept
    {
        return m_defines.empty();
    }

    const std::map<std::string, std::string>& defines() const noexcept
    {
        return m_defines;
    }

    // Canonical key used to index compiled permutation variants.
    std::string canonicalKey() const;

    // Formats `#define K V\n` block injected immediately after `#version ...`.
    std::string buildDefineBlock() const;

private:
    std::map<std::string, std::string> m_defines;
};

struct PreprocessedShader {
    std::string source;
    std::vector<std::filesystem::path> includedFiles;
};

class ShaderPreprocessor
{
public:
    static constexpr std::size_t kMaxSourceBytes = 1024 * 1024;
    static constexpr std::size_t kMaxIncludeDepth = 16;

    // Preprocesses an in-memory GLSL string, resolving `#include "rel/path.glsl"`
    // against AssetRoot and injecting `permutations` right after `#version` (or
    // at line 1 if `#version` is absent). Throws std::runtime_error on missing
    // include, path escape, cycle, or size limit overflow.
    static PreprocessedShader preprocessSource(const std::string& rawSource,
                                               const std::string& virtualOrigin,
                                               const ShaderPermutationSet& permutations = {});

    // Reads a shader asset from AssetRoot and preprocesses it.
    static PreprocessedShader preprocessAsset(const std::string& assetRelativePath,
                                              const ShaderPermutationSet& permutations = {});
};

// Hot-reloadable compiled shader variant with O(1)/cached uniform & block access.
class ShaderVariant
{
public:
    ShaderVariant(std::shared_ptr<rhi::IShaderProgram> program, std::string debugName);

    rhi::IShaderProgram* program() const noexcept
    {
        return m_program.get();
    }
    const std::shared_ptr<rhi::IShaderProgram>& sharedProgram() const noexcept
    {
        return m_program;
    }

    const rhi::ShaderReflection& reflection() const noexcept
    {
        return m_program->reflection();
    }

    // Looks up uniform integer location in the link-time reflection cache
    // (returns -1 if absent; issues zero driver calls).
    std::int32_t uniformLocation(const std::string& name) const;
    const rhi::UniformBlockInfo* uniformBlock(const std::string& name) const;
    const rhi::StorageBlockInfo* storageBlock(const std::string& name) const;

    std::uint64_t reloadRevision() const noexcept
    {
        return m_revision;
    }
    const std::string& debugName() const noexcept
    {
        return m_debugName;
    }

    // Swaps in a newly recompiled program during hot reload.
    void replaceProgram(std::shared_ptr<rhi::IShaderProgram> newProgram) noexcept;

private:
    std::shared_ptr<rhi::IShaderProgram> m_program;
    std::string m_debugName;
    std::uint64_t m_revision = 1;
};

class ShaderSystem
{
public:
    explicit ShaderSystem(rhi::IDevice& device);

    // Loads (or returns cached) graphics shader variant from AssetRoot paths.
    std::shared_ptr<ShaderVariant> loadGraphics(const std::string& vertAssetPath,
                                                const std::string& fragAssetPath,
                                                const ShaderPermutationSet& permutations = {});

    // Loads (or returns cached) compute shader variant from AssetRoot path.
    std::shared_ptr<ShaderVariant> loadCompute(const std::string& compAssetPath,
                                               const ShaderPermutationSet& permutations = {});

    // Compiles from in-memory GLSL (still supports `#include "..."` against AssetRoot).
    std::shared_ptr<ShaderVariant>
    compileGraphicsFromSource(const std::string& debugName, const std::string& vertSource,
                              const std::string& fragSource,
                              const ShaderPermutationSet& permutations = {});

    std::shared_ptr<ShaderVariant>
    compileComputeFromSource(const std::string& debugName, const std::string& compSource,
                             const ShaderPermutationSet& permutations = {});

    // Polls modification timestamps of all tracked root & #included files and
    // recompiles modified variants in place. Returns number of variants reloaded.
    std::size_t reloadModified();

    std::size_t cachedVariantCount() const noexcept
    {
        return m_entries.size();
    }

private:
    struct TrackedEntry {
        bool isCompute = false;
        std::string debugName;
        std::string vertAssetPath;
        std::string fragAssetPath;
        std::string compAssetPath;
        ShaderPermutationSet permutations;
        std::shared_ptr<ShaderVariant> variant;
        std::unordered_map<std::string, std::filesystem::file_time_type> timestamps;
    };

    static std::unordered_map<std::string, std::filesystem::file_time_type>
    captureTimestamps(const std::vector<std::filesystem::path>& files);

    static bool hasModifiedTimestamp(
        const std::unordered_map<std::string, std::filesystem::file_time_type>& recorded);

    rhi::IDevice& m_device;
    std::unordered_map<std::string, TrackedEntry> m_entries;
};

} // namespace ge::render
