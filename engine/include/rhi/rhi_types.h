// engine/include/rhi/rhi_types.h
// Hardware-agnostic RHI descriptors, enums, reflection structures, and state
// cache telemetry (M3-01, D-02, D-03).
//
// Invariant: NO OpenGL headers or GL_* macros may appear anywhere in engine/include/rhi/.
#pragma once

#include <glm/glm.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace ge::rhi
{

enum class BackendType : std::uint8_t { OpenGL46, Mock };

enum class TextureDimension : std::uint8_t { Tex2D, Tex2DArray, TexCube, Tex2DMultisample };

enum class TextureFormat : std::uint8_t {
    RGBA8_UNORM,
    SRGB8_ALPHA8,
    RG8_UNORM,
    R8_UNORM,
    R16F,
    RG16F,
    RGBA16F,
    R11G11B10F,
    R32F,
    RG32F,
    RGBA32F,
    R32UI,
    DEPTH24_STENCIL8,
    DEPTH32F,
    BC7_UNORM,
    BC7_SRGB,
    BC5_UNORM
};

inline constexpr bool isCompressedFormat(TextureFormat fmt) noexcept
{
    return fmt == TextureFormat::BC7_UNORM || fmt == TextureFormat::BC7_SRGB ||
           fmt == TextureFormat::BC5_UNORM;
}

inline constexpr bool isDepthFormat(TextureFormat fmt) noexcept
{
    return fmt == TextureFormat::DEPTH24_STENCIL8 || fmt == TextureFormat::DEPTH32F;
}

inline constexpr bool isSrgbFormat(TextureFormat fmt) noexcept
{
    return fmt == TextureFormat::SRGB8_ALPHA8 || fmt == TextureFormat::BC7_SRGB;
}

enum class TextureUsage : std::uint8_t {
    None = 0,
    Sampled = 1u << 0,
    ColorAttachment = 1u << 1,
    DepthStencilAttachment = 1u << 2,
    Storage = 1u << 3,
    TransferSrc = 1u << 4,
    TransferDst = 1u << 5,
    All = 0x3Fu
};

inline constexpr TextureUsage operator|(TextureUsage a, TextureUsage b) noexcept
{
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
    return static_cast<TextureUsage>(static_cast<std::uint8_t>(a) | static_cast<std::uint8_t>(b));
}

inline constexpr TextureUsage operator&(TextureUsage a, TextureUsage b) noexcept
{
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
    return static_cast<TextureUsage>(static_cast<std::uint8_t>(a) & static_cast<std::uint8_t>(b));
}

inline constexpr bool hasUsage(TextureUsage mask, TextureUsage bit) noexcept
{
    return (static_cast<std::uint8_t>(mask) & static_cast<std::uint8_t>(bit)) != 0u;
}

struct TextureDesc {
    TextureDimension dimension = TextureDimension::Tex2D;
    TextureFormat format = TextureFormat::RGBA8_UNORM;
    std::uint32_t width = 1;
    std::uint32_t height = 1;
    std::uint32_t arrayLayers = 1; // 6 for TexCube
    std::uint32_t mipLevels = 1;
    std::uint32_t samples = 1;
    TextureUsage usage = TextureUsage::Sampled | TextureUsage::TransferDst;
    std::string debugName;

    bool operator==(const TextureDesc& o) const noexcept
    {
        return dimension == o.dimension && format == o.format && width == o.width &&
               height == o.height && arrayLayers == o.arrayLayers && mipLevels == o.mipLevels &&
               samples == o.samples && usage == o.usage;
    }
};

enum class BufferUsage : std::uint8_t {
    None = 0,
    Vertex = 1u << 0,
    Index = 1u << 1,
    Uniform = 1u << 2,
    Storage = 1u << 3,
    Indirect = 1u << 4,
    TransferSrc = 1u << 5,
    TransferDst = 1u << 6,
    All = 0x7Fu
};

inline constexpr BufferUsage operator|(BufferUsage a, BufferUsage b) noexcept
{
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
    return static_cast<BufferUsage>(static_cast<std::uint8_t>(a) | static_cast<std::uint8_t>(b));
}

inline constexpr BufferUsage operator&(BufferUsage a, BufferUsage b) noexcept
{
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
    return static_cast<BufferUsage>(static_cast<std::uint8_t>(a) & static_cast<std::uint8_t>(b));
}
enum class MemoryAccess : std::uint8_t {
    GpuOnly,
    CpuToGpuDynamic,
    CpuToGpuPersistent,
    CpuReadback
};

struct BufferDesc {
    std::size_t size = 0;
    BufferUsage usage = BufferUsage::Vertex;
    MemoryAccess memoryAccess = MemoryAccess::GpuOnly;
    std::string debugName;
};

// Packed exactly like GL's DrawElementsIndirectCommand (20 bytes).
struct DrawIndexedIndirectCommand {
    std::uint32_t indexCount = 0;
    std::uint32_t instanceCount = 0;
    std::uint32_t firstIndex = 0;
    std::int32_t baseVertex = 0;
    std::uint32_t firstInstance = 0;
};
static_assert(sizeof(DrawIndexedIndirectCommand) == 20);

enum class FilterMode : std::uint8_t { Nearest, Linear };

enum class WrapMode : std::uint8_t { Repeat, ClampToEdge, ClampToBorder, MirroredRepeat };

enum class CompareOp : std::uint8_t {
    Never,
    Less,
    Equal,
    LessEqual,
    Greater,
    NotEqual,
    GreaterEqual,
    Always
};

struct SamplerDesc {
    FilterMode minFilter = FilterMode::Linear;
    FilterMode magFilter = FilterMode::Linear;
    FilterMode mipFilter = FilterMode::Linear;
    bool useMipmaps = true;
    WrapMode wrapU = WrapMode::Repeat;
    WrapMode wrapV = WrapMode::Repeat;
    WrapMode wrapW = WrapMode::Repeat;
    float maxAnisotropy = 1.0f;
    bool compareEnable = false;
    CompareOp compareOp = CompareOp::LessEqual;
    std::array<float, 4> borderColor = {1.0f, 1.0f, 1.0f, 1.0f};
    float minLod = -1000.0f;
    float maxLod = 1000.0f;
    std::string debugName;
};

enum class VertexFormat : std::uint8_t { Float, Float2, Float3, Float4, UByte4Norm, Int4, UInt };

struct VertexAttribute {
    std::uint32_t location = 0;
    std::uint32_t binding = 0;
    VertexFormat format = VertexFormat::Float3;
    std::uint32_t offset = 0;
};

struct VertexBinding {
    std::uint32_t binding = 0;
    std::uint32_t stride = 0;
    bool perInstance = false;
};

struct VertexLayoutDesc {
    std::vector<VertexBinding> bindings;
    std::vector<VertexAttribute> attributes;
};

enum class PrimitiveTopology : std::uint8_t { Triangles, Lines, TriangleStrip };

enum class IndexType : std::uint8_t { UInt16, UInt32 };

enum class CullMode : std::uint8_t { None, Back, Front };

enum class FrontFace : std::uint8_t { CounterClockwise, Clockwise };

enum class BlendFactor : std::uint8_t {
    Zero,
    One,
    SrcAlpha,
    OneMinusSrcAlpha,
    DstAlpha,
    OneMinusDstAlpha
};

enum class BlendOp : std::uint8_t { Add, Subtract, ReverseSubtract, Min, Max };

struct RasterState {
    CullMode cullMode = CullMode::Back;
    FrontFace frontFace = FrontFace::CounterClockwise;
    bool wireframe = false;
    bool depthClampEnable = false;
    bool scissorEnable = false;
    bool depthBiasEnable = false;
    float depthBiasConstantFactor = 0.0f;
    float depthBiasSlopeFactor = 0.0f;
    float lineWidth = 1.0f;
};

struct DepthStencilState {
    bool depthTestEnable = true;
    bool depthWriteEnable = true;
    CompareOp depthCompareOp = CompareOp::Less;
};

struct BlendState {
    bool blendEnable = false;
    BlendFactor srcColorFactor = BlendFactor::SrcAlpha;
    BlendFactor dstColorFactor = BlendFactor::OneMinusSrcAlpha;
    BlendOp colorBlendOp = BlendOp::Add;
    BlendFactor srcAlphaFactor = BlendFactor::One;
    BlendFactor dstAlphaFactor = BlendFactor::OneMinusSrcAlpha;
    BlendOp alphaBlendOp = BlendOp::Add;
    bool colorWriteR = true;
    bool colorWriteG = true;
    bool colorWriteB = true;
    bool colorWriteA = true;
};

enum class ShaderStage : std::uint8_t { Vertex, Fragment, Geometry, Compute };

struct ShaderProgramDesc {
    std::string vertexSource;
    std::string fragmentSource;
    std::string geometrySource;
    std::string computeSource;
    std::string debugName;
};

struct UniformInfo {
    std::string name;
    std::int32_t location = -1;
    std::uint32_t glType = 0;
    std::int32_t arraySize = 1;
};

struct UniformBlockInfo {
    std::string name;
    std::uint32_t blockIndex = 0;
    std::uint32_t binding = 0;
    std::size_t byteSize = 0;
};

struct StorageBlockInfo {
    std::string name;
    std::uint32_t blockIndex = 0;
    std::uint32_t binding = 0;
    std::size_t byteSize = 0;
};

struct ShaderReflection {
    std::unordered_map<std::string, UniformInfo> uniforms;
    std::unordered_map<std::string, UniformBlockInfo> uniformBlocks;
    std::unordered_map<std::string, StorageBlockInfo> storageBlocks;

    std::int32_t uniformLocation(const std::string& name) const
    {
        const auto it = uniforms.find(name);
        return it != uniforms.end() ? it->second.location : -1;
    }
};

struct Viewport {
    float x = 0.0f;
    float y = 0.0f;
    float width = 1280.0f;
    float height = 720.0f;
    float minDepth = 0.0f;
    float maxDepth = 1.0f;
};

struct ScissorRect {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

enum class LoadOp : std::uint8_t { Load, Clear, DontCare };

enum class StoreOp : std::uint8_t { Store, DontCare };

enum class ImageAccess : std::uint8_t { ReadOnly, WriteOnly, ReadWrite };

enum class MemoryBarrierFlags : std::uint8_t {
    None = 0,
    ShaderStorage = 1u << 0,
    ShaderImageAccess = 1u << 1,
    TextureFetch = 1u << 2,
    Uniform = 1u << 3,
    BufferUpdate = 1u << 4,
    Framebuffer = 1u << 5,
    Command = 1u << 6,
    All = 0x7Fu
};

inline constexpr MemoryBarrierFlags operator|(MemoryBarrierFlags a, MemoryBarrierFlags b) noexcept
{
    // NOLINTNEXTLINE(clang-analyzer-optin.core.EnumCastOutOfRange)
    return static_cast<MemoryBarrierFlags>(static_cast<std::uint8_t>(a) |
                                           static_cast<std::uint8_t>(b));
}

struct DrawElementsIndirectCommand {
    std::uint32_t count = 0;
    std::uint32_t instanceCount = 0;
    std::uint32_t firstIndex = 0;
    std::int32_t baseVertex = 0;
    std::uint32_t baseInstance = 0;
};

struct StateCacheStats {
    std::uint64_t stateChanges = 0;
    std::uint64_t stateCacheHits = 0;
    std::uint64_t pipelineBinds = 0;
    std::uint64_t pipelineCacheHits = 0;
    std::uint64_t fboBinds = 0;
    std::uint64_t fboCacheHits = 0;
    std::uint64_t resourceBinds = 0;
    std::uint64_t resourceCacheHits = 0;
};

struct DeviceCapabilities {
    BackendType backend = BackendType::OpenGL46;
    std::string vendor;
    std::string renderer;
    std::string version;
    int majorVersion = 4;
    int minorVersion = 6;
    std::uint32_t maxSamples = 4;
    float maxAnisotropy = 1.0f;
    bool supportsBC7 = false;
    bool supportsBC5 = false;
    bool supportsPersistentMapping = false;
    bool supportsCompute = false;
    bool supportsDebugOutput = false;
};

} // namespace ge::rhi
