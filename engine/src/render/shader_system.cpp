// engine/src/render/shader_system.cpp
// M3-02 Shader System implementation.
#include "render/shader_system.h"

#include "core/asset_path.h"
#include "core/log.h"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <unordered_set>
#include <utility>

namespace ge::render
{

// ---------------------------------------------------------------------------
// ShaderPermutationSet
// ---------------------------------------------------------------------------
void ShaderPermutationSet::setDefine(std::string name, std::string value)
{
    m_defines[std::move(name)] = std::move(value);
}

void ShaderPermutationSet::setFlag(std::string name, bool enabled)
{
    if (enabled) {
        m_defines[std::move(name)] = "1";
    } else {
        m_defines.erase(name);
    }
}

void ShaderPermutationSet::setInt(std::string name, int value)
{
    m_defines[std::move(name)] = std::to_string(value);
}

std::string ShaderPermutationSet::canonicalKey() const
{
    std::string out;
    for (const auto& [k, v] : m_defines) {
        if (!out.empty()) {
            out += ';';
        }
        out += k;
        out += '=';
        out += v;
    }
    return out;
}

std::string ShaderPermutationSet::buildDefineBlock() const
{
    std::string out;
    for (const auto& [k, v] : m_defines) {
        out += "#define ";
        out += k;
        out += ' ';
        out += v;
        out += '\n';
    }
    return out;
}

// ---------------------------------------------------------------------------
// ShaderPreprocessor
// ---------------------------------------------------------------------------
namespace
{

std::string readBoundedFileText(const std::filesystem::path& fullPath, std::size_t maxBytes)
{
    std::ifstream file(fullPath, std::ios::binary | std::ios::ate);
    if (!file) {
        throw std::runtime_error("ShaderPreprocessor: cannot open file: " + fullPath.string());
    }
    const std::streamoff size = file.tellg();
    if (size < 0 || static_cast<std::size_t>(size) > maxBytes) {
        throw std::runtime_error("ShaderPreprocessor: file exceeds size limit: " +
                                 fullPath.string());
    }
    std::string text(static_cast<std::size_t>(size), '\0');
    file.seekg(0, std::ios::beg);
    if (!text.empty()) {
        file.read(text.data(), size);
        if (file.gcount() != size) {
            throw std::runtime_error("ShaderPreprocessor: short read: " + fullPath.string());
        }
    }
    return text;
}

bool parseIncludeDirective(const std::string& line, std::string& outPath)
{
    std::size_t pos = line.find_first_not_of(" \t");
    if (pos == std::string::npos || line[pos] != '#') {
        return false;
    }
    ++pos;
    pos = line.find_first_not_of(" \t", pos);
    if (pos == std::string::npos || line.compare(pos, 7, "include") != 0) {
        return false;
    }
    pos += 7;
    pos = line.find_first_not_of(" \t", pos);
    if (pos == std::string::npos || (line[pos] != '"' && line[pos] != '<')) {
        return false;
    }
    const char closing = (line[pos] == '"') ? '"' : '>';
    ++pos;
    const std::size_t endQuote = line.find(closing, pos);
    if (endQuote == std::string::npos || endQuote == pos) {
        throw std::runtime_error("ShaderPreprocessor: malformed #include directive: " + line);
    }
    outPath = line.substr(pos, endQuote - pos);
    return true;
}

void expandRecursive(const std::string& source, const std::string& currentAssetRelDir,
                     std::size_t depth, std::unordered_set<std::string>& includeStack,
                     std::vector<std::filesystem::path>& allIncluded, std::string& output)
{
    if (depth > ShaderPreprocessor::kMaxIncludeDepth) {
        throw std::runtime_error("ShaderPreprocessor: maximum #include depth exceeded");
    }

    std::istringstream stream(source);
    std::string line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        std::string incTarget;
        if (parseIncludeDirective(line, incTarget)) {
            // Try relative to including shader's folder first, then root-relative
            std::filesystem::path resolved;
            std::string candidateRel = incTarget;
            if (!currentAssetRelDir.empty()) {
                std::string localCandidate = currentAssetRelDir;
                localCandidate += '/';
                localCandidate += incTarget;
                if (AssetRoot::resolve(localCandidate, resolved) &&
                    std::filesystem::exists(resolved)) {
                    candidateRel = localCandidate;
                } else if (!AssetRoot::resolve(incTarget, resolved)) {
                    throw std::runtime_error("ShaderPreprocessor: rejected #include path: " +
                                             incTarget);
                }
            } else if (!AssetRoot::resolve(incTarget, resolved)) {
                throw std::runtime_error("ShaderPreprocessor: rejected #include path: " +
                                         incTarget);
            }

            const std::string canonicalStr = resolved.lexically_normal().string();
            if (includeStack.find(canonicalStr) != includeStack.end()) {
                throw std::runtime_error("ShaderPreprocessor: cyclic #include detected: " +
                                         incTarget);
            }

            const std::string incText =
                readBoundedFileText(resolved, ShaderPreprocessor::kMaxSourceBytes);
            if (std::find(allIncluded.begin(), allIncluded.end(), resolved) == allIncluded.end()) {
                allIncluded.push_back(resolved);
            }

            const std::filesystem::path relParent =
                std::filesystem::path(candidateRel).parent_path();
            includeStack.insert(canonicalStr);
            expandRecursive(incText, relParent.generic_string(), depth + 1, includeStack,
                            allIncluded, output);
            includeStack.erase(canonicalStr);

            if (output.size() > ShaderPreprocessor::kMaxSourceBytes * 2u) {
                throw std::runtime_error(
                    "ShaderPreprocessor: expanded source exceeds maximum byte cap");
            }
        } else {
            output += line;
            output += '\n';
        }
    }
}

std::string injectDefinesAfterVersion(const std::string& expanded, const std::string& defineBlock)
{
    if (defineBlock.empty()) {
        return expanded;
    }

    std::istringstream stream(expanded);
    std::string firstLine;
    if (std::getline(stream, firstLine)) {
        const std::size_t nonWs = firstLine.find_first_not_of(" \t");
        if (nonWs != std::string::npos && firstLine.compare(nonWs, 8, "#version") == 0) {
            std::string rest;
            const std::streampos pos = stream.tellg();
            if (pos != std::streampos(-1)) {
                rest = expanded.substr(static_cast<std::size_t>(pos));
            }
            return firstLine + "\n" + defineBlock + rest;
        }
    }
    return defineBlock + expanded;
}

} // namespace

PreprocessedShader ShaderPreprocessor::preprocessSource(const std::string& rawSource,
                                                        const std::string& virtualOrigin,
                                                        const ShaderPermutationSet& permutations)
{
    if (rawSource.size() > kMaxSourceBytes) {
        throw std::runtime_error("ShaderPreprocessor: raw source exceeds size limit (" +
                                 virtualOrigin + ")");
    }
    const std::string relDir = std::filesystem::path(virtualOrigin).parent_path().generic_string();
    std::unordered_set<std::string> stack;
    PreprocessedShader result;
    std::string expanded;
    expanded.reserve(rawSource.size() + 256);
    expandRecursive(rawSource, relDir, 0, stack, result.includedFiles, expanded);
    result.source = injectDefinesAfterVersion(expanded, permutations.buildDefineBlock());
    return result;
}

PreprocessedShader ShaderPreprocessor::preprocessAsset(const std::string& assetRelativePath,
                                                       const ShaderPermutationSet& permutations)
{
    std::filesystem::path resolved;
    if (!AssetRoot::resolve(assetRelativePath, resolved)) {
        throw std::runtime_error("ShaderPreprocessor: invalid asset path: " + assetRelativePath);
    }
    const std::string raw = readBoundedFileText(resolved, kMaxSourceBytes);
    std::unordered_set<std::string> stack;
    stack.insert(resolved.lexically_normal().string());

    PreprocessedShader result;
    result.includedFiles.push_back(resolved);

    const std::string relDir =
        std::filesystem::path(assetRelativePath).parent_path().generic_string();
    std::string expanded;
    expanded.reserve(raw.size() + 256);
    expandRecursive(raw, relDir, 0, stack, result.includedFiles, expanded);
    result.source = injectDefinesAfterVersion(expanded, permutations.buildDefineBlock());
    return result;
}

// ---------------------------------------------------------------------------
// ShaderVariant
// ---------------------------------------------------------------------------
ShaderVariant::ShaderVariant(std::shared_ptr<rhi::IShaderProgram> program, std::string debugName)
    : m_program(std::move(program)), m_debugName(std::move(debugName))
{
    if (!m_program) {
        throw std::runtime_error("ShaderVariant: null IShaderProgram");
    }
}

std::int32_t ShaderVariant::uniformLocation(const std::string& name) const
{
    return m_program->reflection().uniformLocation(name);
}

const rhi::UniformBlockInfo* ShaderVariant::uniformBlock(const std::string& name) const
{
    const auto& blocks = m_program->reflection().uniformBlocks;
    const auto it = blocks.find(name);
    return it != blocks.end() ? &it->second : nullptr;
}

const rhi::StorageBlockInfo* ShaderVariant::storageBlock(const std::string& name) const
{
    const auto& blocks = m_program->reflection().storageBlocks;
    const auto it = blocks.find(name);
    return it != blocks.end() ? &it->second : nullptr;
}

void ShaderVariant::replaceProgram(std::shared_ptr<rhi::IShaderProgram> newProgram) noexcept
{
    if (newProgram) {
        m_program = std::move(newProgram);
        ++m_revision;
    }
}

// ---------------------------------------------------------------------------
// ShaderSystem
// ---------------------------------------------------------------------------
ShaderSystem::ShaderSystem(rhi::IDevice& device) : m_device(device) {}

std::unordered_map<std::string, std::filesystem::file_time_type>
ShaderSystem::captureTimestamps(const std::vector<std::filesystem::path>& files)
{
    std::unordered_map<std::string, std::filesystem::file_time_type> stamps;
    std::error_code ec;
    for (const auto& f : files) {
        const auto wt = std::filesystem::last_write_time(f, ec);
        if (!ec) {
            stamps[f.string()] = wt;
        }
    }
    return stamps;
}

bool ShaderSystem::hasModifiedTimestamp(
    const std::unordered_map<std::string, std::filesystem::file_time_type>& recorded)
{
    std::error_code ec;
    for (const auto& [pathStr, oldTime] : recorded) {
        const auto curTime = std::filesystem::last_write_time(pathStr, ec);
        if (ec || curTime != oldTime) {
            return true;
        }
    }
    return false;
}

std::shared_ptr<ShaderVariant> ShaderSystem::loadGraphics(const std::string& vertAssetPath,
                                                          const std::string& fragAssetPath,
                                                          const ShaderPermutationSet& permutations)
{
    const std::string permKey = permutations.canonicalKey();
    const std::string cacheKey = "GFX|" + vertAssetPath + "|" + fragAssetPath + "|" + permKey;
    if (const auto it = m_entries.find(cacheKey); it != m_entries.end()) {
        return it->second.variant;
    }

    PreprocessedShader vert = ShaderPreprocessor::preprocessAsset(vertAssetPath, permutations);
    PreprocessedShader frag = ShaderPreprocessor::preprocessAsset(fragAssetPath, permutations);

    rhi::ShaderProgramDesc progDesc;
    progDesc.vertexSource = std::move(vert.source);
    progDesc.fragmentSource = std::move(frag.source);
    progDesc.debugName = permKey.empty()
                             ? (vertAssetPath + "+" + fragAssetPath)
                             : (vertAssetPath + "+" + fragAssetPath + "[" + permKey + "]");

    auto program = m_device.createShaderProgram(progDesc);
    auto variant = std::make_shared<ShaderVariant>(std::move(program), progDesc.debugName);

    std::vector<std::filesystem::path> allDeps = std::move(vert.includedFiles);
    for (auto& p : frag.includedFiles) {
        if (std::find(allDeps.begin(), allDeps.end(), p) == allDeps.end()) {
            allDeps.push_back(std::move(p));
        }
    }

    TrackedEntry entry;
    entry.isCompute = false;
    entry.debugName = progDesc.debugName;
    entry.vertAssetPath = vertAssetPath;
    entry.fragAssetPath = fragAssetPath;
    entry.permutations = permutations;
    entry.variant = variant;
    entry.timestamps = captureTimestamps(allDeps);
    m_entries.emplace(cacheKey, std::move(entry));

    return variant;
}

std::shared_ptr<ShaderVariant> ShaderSystem::loadCompute(const std::string& compAssetPath,
                                                         const ShaderPermutationSet& permutations)
{
    const std::string permKey = permutations.canonicalKey();
    const std::string cacheKey = "COMP|" + compAssetPath + "|" + permKey;
    if (const auto it = m_entries.find(cacheKey); it != m_entries.end()) {
        return it->second.variant;
    }

    PreprocessedShader comp = ShaderPreprocessor::preprocessAsset(compAssetPath, permutations);

    rhi::ShaderProgramDesc progDesc;
    progDesc.computeSource = std::move(comp.source);
    progDesc.debugName = permKey.empty() ? compAssetPath : (compAssetPath + "[" + permKey + "]");

    auto program = m_device.createShaderProgram(progDesc);
    auto variant = std::make_shared<ShaderVariant>(std::move(program), progDesc.debugName);

    TrackedEntry entry;
    entry.isCompute = true;
    entry.debugName = progDesc.debugName;
    entry.compAssetPath = compAssetPath;
    entry.permutations = permutations;
    entry.variant = variant;
    entry.timestamps = captureTimestamps(comp.includedFiles);
    m_entries.emplace(cacheKey, std::move(entry));

    return variant;
}

std::shared_ptr<ShaderVariant>
ShaderSystem::compileGraphicsFromSource(const std::string& debugName, const std::string& vertSource,
                                        const std::string& fragSource,
                                        const ShaderPermutationSet& permutations)
{
    PreprocessedShader vert =
        ShaderPreprocessor::preprocessSource(vertSource, debugName + ".vert", permutations);
    PreprocessedShader frag =
        ShaderPreprocessor::preprocessSource(fragSource, debugName + ".frag", permutations);

    rhi::ShaderProgramDesc progDesc;
    progDesc.vertexSource = std::move(vert.source);
    progDesc.fragmentSource = std::move(frag.source);
    progDesc.debugName = debugName;

    auto program = m_device.createShaderProgram(progDesc);
    return std::make_shared<ShaderVariant>(std::move(program), debugName);
}

std::shared_ptr<ShaderVariant>
ShaderSystem::compileComputeFromSource(const std::string& debugName, const std::string& compSource,
                                       const ShaderPermutationSet& permutations)
{
    PreprocessedShader comp =
        ShaderPreprocessor::preprocessSource(compSource, debugName + ".comp", permutations);

    rhi::ShaderProgramDesc progDesc;
    progDesc.computeSource = std::move(comp.source);
    progDesc.debugName = debugName;

    auto program = m_device.createShaderProgram(progDesc);
    return std::make_shared<ShaderVariant>(std::move(program), debugName);
}

std::size_t ShaderSystem::reloadModified()
{
    std::size_t reloaded = 0;
    for (auto& [key, entry] : m_entries) {
        if (entry.timestamps.empty() || !hasModifiedTimestamp(entry.timestamps)) {
            continue;
        }
        try {
            if (entry.isCompute) {
                PreprocessedShader comp =
                    ShaderPreprocessor::preprocessAsset(entry.compAssetPath, entry.permutations);
                rhi::ShaderProgramDesc desc;
                desc.computeSource = std::move(comp.source);
                desc.debugName = entry.debugName;
                auto newProgram = m_device.createShaderProgram(desc);
                entry.variant->replaceProgram(std::move(newProgram));
                entry.timestamps = captureTimestamps(comp.includedFiles);
            } else {
                PreprocessedShader vert =
                    ShaderPreprocessor::preprocessAsset(entry.vertAssetPath, entry.permutations);
                PreprocessedShader frag =
                    ShaderPreprocessor::preprocessAsset(entry.fragAssetPath, entry.permutations);
                rhi::ShaderProgramDesc desc;
                desc.vertexSource = std::move(vert.source);
                desc.fragmentSource = std::move(frag.source);
                desc.debugName = entry.debugName;
                auto newProgram = m_device.createShaderProgram(desc);
                entry.variant->replaceProgram(std::move(newProgram));

                std::vector<std::filesystem::path> allDeps = std::move(vert.includedFiles);
                for (auto& p : frag.includedFiles) {
                    if (std::find(allDeps.begin(), allDeps.end(), p) == allDeps.end()) {
                        allDeps.push_back(std::move(p));
                    }
                }
                entry.timestamps = captureTimestamps(allDeps);
            }
            ++reloaded;
            GE_LOG_INFO("ShaderSystem: hot-reloaded " << entry.debugName);
        } catch (const std::exception& err) {
            // Keep the previous valid shader program active; only update
            // timestamps so we do not spam compile attempts on every frame
            // until the user saves again.
            std::vector<std::filesystem::path> paths;
            paths.reserve(entry.timestamps.size());
            for (const auto& [p, _] : entry.timestamps) {
                paths.emplace_back(p);
            }
            entry.timestamps = captureTimestamps(paths);
            GE_LOG_ERROR("ShaderSystem: hot-reload failed for "
                         << entry.debugName << " (keeping previous shader): " << err.what());
        }
    }
    return reloaded;
}

} // namespace ge::render
