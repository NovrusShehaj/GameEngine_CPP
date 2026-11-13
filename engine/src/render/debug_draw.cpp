// engine/src/render/debug_draw.cpp
// M3-09 DebugDraw implementation (3D lines, shapes, frustums, and 8x8 bitmap font).
#include "render/debug_draw.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace ge::render
{

namespace
{

const char* kLineVertGlsl = R"(#version 460 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aColor;

uniform mat4 uViewProj;
out vec4 vColor;

void main() {
    vColor = aColor;
    gl_Position = uViewProj * vec4(aPos, 1.0);
}
)";

const char* kLineFragGlsl = R"(#version 460 core
in vec4 vColor;
out vec4 FragColor;

void main() {
    FragColor = vColor;
}
)";

const char* kTextVertGlsl = R"(#version 460 core
layout(location = 0) in vec2 aScreenPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in vec4 aColor;

uniform vec2 uViewportSize;

out vec2 vUV;
out vec4 vColor;

void main() {
    vUV = aUV;
    vColor = aColor;
    vec2 ndc = vec2(
        (aScreenPos.x / max(uViewportSize.x, 1.0)) * 2.0 - 1.0,
        1.0 - (aScreenPos.y / max(uViewportSize.y, 1.0)) * 2.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
}
)";

const char* kTextFragGlsl = R"(#version 460 core
layout(binding = 0) uniform sampler2D uFontTex;

in vec2 vUV;
in vec4 vColor;
out vec4 FragColor;

void main() {
    float alpha = texture(uFontTex, vUV).r;
    if (alpha < 0.25) {
        discard;
    }
    FragColor = vec4(vColor.rgb, vColor.a * alpha);
}
)";

// Compact 95-glyph printable ASCII (32..126) 8x8 bitmap table (MSB = left pixel).
const std::uint64_t kFont8x8[95] = {
    0x0000000000000000ULL, // ' '
    0x183C3C1818001800ULL, // '!'
    0x6C6C240000000000ULL, // '"'
    0x6C6CFE6CFE6C6C00ULL, // '#'
    0x183E603C067C1800ULL, // '$'
    0x00C6CC183066C600ULL, // '%'
    0x386C3876DCCE7600ULL, // '&'
    0x1818300000000000ULL, // '''
    0x0C18303030180C00ULL, // '('
    0x30180C0C0C183000ULL, // ')'
    0x00663CFF3C660000ULL, // '*'
    0x0018187E18180000ULL, // '+'
    0x0000000000181830ULL, // ','
    0x0000007E00000000ULL, // '-'
    0x0000000000181800ULL, // '.'
    0x060C183060C08000ULL, // '/'
    0x7CC6CEDEF6E67C00ULL, // '0'
    0x1838181818187E00ULL, // '1'
    0x7CC6061C3066FE00ULL, // '2'
    0x7CC6063C06C67C00ULL, // '3'
    0x1C3C6CCCFE0C1E00ULL, // '4'
    0xFEC0FC0606C67C00ULL, // '5'
    0x3860C0FCC6C67C00ULL, // '6'
    0xFEC60C1830303000ULL, // '7'
    0x7CC6C67CC6C67C00ULL, // '8'
    0x7CC6C67E060C7800ULL, // '9'
    0x0018180000181800ULL, // ':'
    0x0018180000181830ULL, // ';'
    0x0C18306030180C00ULL, // '<'
    0x00007E00007E0000ULL, // '='
    0x6030180C18306000ULL, // '>'
    0x7CC60C1818001800ULL, // '?'
    0x7CC6DEDEDE607C00ULL, // '@'
    0x386CC6FEC6C6C600ULL, // 'A'
    0xFC66667C6666FC00ULL, // 'B'
    0x3C66C0C0C0663C00ULL, // 'C'
    0xF86C6666666CF800ULL, // 'D'
    0xFE6268786862FE00ULL, // 'E'
    0xFE6268786860F000ULL, // 'F'
    0x3C66C0C0CE663E00ULL, // 'G'
    0xC6C6C6FEC6C6C600ULL, // 'H'
    0x3C18181818183C00ULL, // 'I'
    0x1E0C0C0CCCcc7800ULL, // 'J'
    0xE6666C786C66E600ULL, // 'K'
    0xF06060606266FE00ULL, // 'L'
    0xC6EEFEFED6C6C600ULL, // 'M'
    0xC6E6F6DECEC6C600ULL, // 'N'
    0x7CC6C6C6C6C67C00ULL, // 'O'
    0xFC66667C6060F000ULL, // 'P'
    0x7CC6C6C6D6DE7C06ULL, // 'Q'
    0xFC66667C6C66E600ULL, // 'R'
    0x7CC660380EC67C00ULL, // 'S'
    0x7E7E5A1818183C00ULL, // 'T'
    0xC6C6C6C6C6C67C00ULL, // 'U'
    0xC6C6C6C6C66C3800ULL, // 'V'
    0xC6C6C6D6FE6C6C00ULL, // 'W'
    0xC6C66C386CC6C600ULL, // 'X'
    0x6666663C18183C00ULL, // 'Y'
    0xFEC68C183266FE00ULL, // 'Z'
    0x3C30303030303C00ULL, // '['
    0xC06030180C060200ULL, // '\'
    0x3C0C0C0C0C0C3C00ULL, // ']'
    0x10386CC600000000ULL, // '^'
    0x00000000000000FFULL, // '_'
    0x30180C0000000000ULL, // '`'
    0x0000780C7CCC7600ULL, // 'a'
    0xE0607C666666DC00ULL, // 'b'
    0x00007CC6C0C67C00ULL, // 'c'
    0x1C0C7CCCccCC7600ULL, // 'd'
    0x00007CC6FEC07C00ULL, // 'e'
    0x386C60F06060F000ULL, // 'f'
    0x000076CCCC7C0CF8ULL, // 'g'
    0xE0606C766666E600ULL, // 'h'
    0x1800381818183C00ULL, // 'i'
    0x060006060666663CULL, // 'j'
    0xE060666C786CE600ULL, // 'k'
    0x3818181818183C00ULL, // 'l'
    0x0000ECFED6D6C600ULL, // 'm'
    0x0000DC6666666600ULL, // 'n'
    0x00007CC6C6C67C00ULL, // 'o'
    0x0000DC66667C60F0ULL, // 'p'
    0x000076CCCC7C0C1EULL, // 'q'
    0x0000DC766660F000ULL, // 'r'
    0x00007CC07C06FC00ULL, // 's'
    0x3030FC3030361C00ULL, // 't'
    0x0000CCCCccCC7600ULL, // 'u'
    0x0000C6C6C66C3800ULL, // 'v'
    0x0000C6D6FEFE6C00ULL, // 'w'
    0x0000C66C386CC600ULL, // 'x'
    0x0000C6C6CE7606FCULL, // 'y'
    0x0000FE8C1832FE00ULL, // 'z'
    0x0E18187018180E00ULL, // '{'
    0x1818180018181800ULL, // '|'
    0x7018180E18187000ULL, // '}'
    0x76DC000000000000ULL, // '~'
};

} // namespace

DebugDraw::DebugDraw(rhi::IDevice& device, ShaderSystem& shaders, std::size_t maxVertices)
    : m_device(device), m_maxVertices(std::max<std::size_t>(1024, maxVertices))
{
    rhi::BufferDesc lineBufDesc;
    lineBufDesc.size = m_maxVertices * sizeof(DebugLineVert);
    lineBufDesc.usage = rhi::BufferUsage::Vertex;
    lineBufDesc.memoryAccess = rhi::MemoryAccess::CpuToGpuPersistent;
    lineBufDesc.debugName = "DebugDraw:LineVBO";
    m_lineVbo = m_device.createBuffer(lineBufDesc);

    rhi::BufferDesc textBufDesc;
    textBufDesc.size = m_maxVertices * sizeof(DebugTextVert);
    textBufDesc.usage = rhi::BufferUsage::Vertex;
    textBufDesc.memoryAccess = rhi::MemoryAccess::CpuToGpuPersistent;
    textBufDesc.debugName = "DebugDraw:TextVBO";
    m_textVbo = m_device.createBuffer(textBufDesc);

    // Build 128x64 R8_UNORM font atlas (16 columns x 6 rows of 8x8 glyphs)
    constexpr std::uint32_t kAtlasW = 128;
    constexpr std::uint32_t kAtlasH = 64;
    std::vector<std::uint8_t> atlasPixels(static_cast<std::size_t>(kAtlasW) * kAtlasH, 0u);
    for (std::size_t g = 0; g < 95; ++g) {
        const std::uint32_t cellX = static_cast<std::uint32_t>(g % 16u) * 8u;
        const std::uint32_t cellY = static_cast<std::uint32_t>(g / 16u) * 8u;
        const std::uint64_t bitmap = kFont8x8[g];
        for (std::uint32_t row = 0; row < 8; ++row) {
            const auto rowByte = static_cast<std::uint8_t>((bitmap >> ((7u - row) * 8u)) & 0xFFu);
            for (std::uint32_t col = 0; col < 8; ++col) {
                const bool on = ((static_cast<unsigned int>(rowByte) >> (7u - col)) & 1u) != 0u;
                atlasPixels[(cellY + row) * kAtlasW + (cellX + col)] = on ? 255u : 0u;
            }
        }
    }

    rhi::TextureDesc fontDesc;
    fontDesc.dimension = rhi::TextureDimension::Tex2D;
    fontDesc.format = rhi::TextureFormat::R8_UNORM;
    fontDesc.width = kAtlasW;
    fontDesc.height = kAtlasH;
    fontDesc.mipLevels = 1;
    fontDesc.usage = rhi::TextureUsage::Sampled | rhi::TextureUsage::TransferDst;
    fontDesc.debugName = "DebugDraw:FontAtlas8x8";
    m_fontAtlas = m_device.createTexture(fontDesc, atlasPixels.data(), atlasPixels.size());

    rhi::SamplerDesc samp;
    samp.minFilter = rhi::FilterMode::Nearest;
    samp.magFilter = rhi::FilterMode::Nearest;
    samp.useMipmaps = false;
    samp.wrapU = rhi::WrapMode::ClampToEdge;
    samp.wrapV = rhi::WrapMode::ClampToEdge;
    samp.debugName = "DebugDraw:FontSampler";
    m_fontSampler = m_device.createSampler(samp);

    m_lineShader =
        shaders.compileGraphicsFromSource("DebugDraw:Lines", kLineVertGlsl, kLineFragGlsl);
    rhi::GraphicsPipelineDesc linePipe;
    linePipe.shader = m_lineShader->sharedProgram();
    linePipe.topology = rhi::PrimitiveTopology::Lines;
    linePipe.vertexLayout.bindings = {{0, sizeof(DebugLineVert), false}};
    linePipe.vertexLayout.attributes = {
        {0, 0, rhi::VertexFormat::Float3, 0},
        {1, 0, rhi::VertexFormat::Float4,
         static_cast<std::uint32_t>(offsetof(DebugLineVert, color))},
    };
    linePipe.raster.cullMode = rhi::CullMode::None;
    linePipe.depthStencil.depthTestEnable = false;
    linePipe.depthStencil.depthWriteEnable = false;
    linePipe.blend.blendEnable = true;
    linePipe.debugName = "Pipeline:DebugLines";
    m_linePipe = m_device.createGraphicsPipeline(linePipe);

    m_textShader =
        shaders.compileGraphicsFromSource("DebugDraw:Text", kTextVertGlsl, kTextFragGlsl);
    rhi::GraphicsPipelineDesc textPipe;
    textPipe.shader = m_textShader->sharedProgram();
    textPipe.topology = rhi::PrimitiveTopology::Triangles;
    textPipe.vertexLayout.bindings = {{0, sizeof(DebugTextVert), false}};
    textPipe.vertexLayout.attributes = {
        {0, 0, rhi::VertexFormat::Float2, 0},
        {1, 0, rhi::VertexFormat::Float2, static_cast<std::uint32_t>(offsetof(DebugTextVert, uv))},
        {2, 0, rhi::VertexFormat::Float4,
         static_cast<std::uint32_t>(offsetof(DebugTextVert, color))},
    };
    textPipe.raster.cullMode = rhi::CullMode::None;
    textPipe.depthStencil.depthTestEnable = false;
    textPipe.depthStencil.depthWriteEnable = false;
    textPipe.blend.blendEnable = true;
    textPipe.debugName = "Pipeline:DebugText";
    m_textPipe = m_device.createGraphicsPipeline(textPipe);
}

void DebugDraw::clear()
{
    m_lineVerts.clear();
    m_textVerts.clear();
    m_pending3dLabels.clear();
}

void DebugDraw::addLine(const glm::dvec3& worldA, const glm::dvec3& worldB, const glm::vec4& color)
{
    if (m_lineVerts.size() + 2 > m_maxVertices) {
        return;
    }
    const glm::vec3 relA(worldA - m_cameraOrigin);
    const glm::vec3 relB(worldB - m_cameraOrigin);
    m_lineVerts.push_back(DebugLineVert{relA, color});
    m_lineVerts.push_back(DebugLineVert{relB, color});
}

void DebugDraw::addAABB(const AABB& box, const glm::vec4& color)
{
    if (!box.valid()) {
        return;
    }
    const glm::dvec3 mn(box.min);
    const glm::dvec3 mx(box.max);
    const std::array<glm::dvec3, 8> c = {{
        {mn.x, mn.y, mn.z},
        {mx.x, mn.y, mn.z},
        {mx.x, mx.y, mn.z},
        {mn.x, mx.y, mn.z},
        {mn.x, mn.y, mx.z},
        {mx.x, mn.y, mx.z},
        {mx.x, mx.y, mx.z},
        {mn.x, mx.y, mx.z},
    }};
    const int edges[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6},
                              {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& e : edges) {
        addLine(c[static_cast<std::size_t>(e[0])], c[static_cast<std::size_t>(e[1])], color);
    }
}

void DebugDraw::addSphere(const glm::dvec3& worldCenter, float radius, const glm::vec4& color,
                          std::uint32_t segments)
{
    segments = std::max(8u, segments);
    const double step = 2.0 * std::numbers::pi / static_cast<double>(segments);
    for (std::uint32_t i = 0; i < segments; ++i) {
        const double a0 = static_cast<double>(i) * step;
        const double a1 = static_cast<double>(i + 1u) * step;
        const auto radD = static_cast<double>(radius);
        const double c0 = std::cos(a0) * radD;
        const double s0 = std::sin(a0) * radD;
        const double c1 = std::cos(a1) * radD;
        const double s1 = std::sin(a1) * radD;

        addLine(worldCenter + glm::dvec3(c0, s0, 0.0), worldCenter + glm::dvec3(c1, s1, 0.0),
                color);
        addLine(worldCenter + glm::dvec3(c0, 0.0, s0), worldCenter + glm::dvec3(c1, 0.0, s1),
                color);
        addLine(worldCenter + glm::dvec3(0.0, c0, s0), worldCenter + glm::dvec3(0.0, c1, s1),
                color);
    }
}

void DebugDraw::addAxes(const glm::dvec3& worldOrigin, float length)
{
    addLine(worldOrigin, worldOrigin + glm::dvec3(length, 0.0, 0.0),
            glm::vec4(1.0f, 0.2f, 0.2f, 1.0f));
    addLine(worldOrigin, worldOrigin + glm::dvec3(0.0, length, 0.0),
            glm::vec4(0.2f, 1.0f, 0.2f, 1.0f));
    addLine(worldOrigin, worldOrigin + glm::dvec3(0.0, 0.0, length),
            glm::vec4(0.2f, 0.5f, 1.0f, 1.0f));
}

void DebugDraw::addGrid(double yPlane, int halfLines, float spacing, const glm::vec4& color)
{
    const double extent = static_cast<double>(halfLines) * static_cast<double>(spacing);
    for (int i = -halfLines; i <= halfLines; ++i) {
        const double c = static_cast<double>(i) * static_cast<double>(spacing);
        addLine(glm::dvec3(c, yPlane, -extent), glm::dvec3(c, yPlane, extent), color);
        addLine(glm::dvec3(-extent, yPlane, c), glm::dvec3(extent, yPlane, c), color);
    }
}

void DebugDraw::addFrustum(const glm::mat4& invCameraRelViewProj, const glm::vec4& color)
{
    std::array<glm::dvec3, 8> pts{};
    std::size_t idx = 0;
    for (int z = 0; z < 2; ++z) {
        for (int y = 0; y < 2; ++y) {
            for (int x = 0; x < 2; ++x) {
                const glm::vec4 p =
                    invCameraRelViewProj *
                    glm::vec4(x ? 1.0f : -1.0f, y ? 1.0f : -1.0f, z ? 1.0f : -1.0f, 1.0f);
                pts[idx++] = m_cameraOrigin + glm::dvec3(glm::vec3(p) / p.w);
            }
        }
    }
    const int edges[12][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0}, {4, 5}, {5, 7},
                              {7, 6}, {6, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& e : edges) {
        addLine(pts[static_cast<std::size_t>(e[0])], pts[static_cast<std::size_t>(e[1])], color);
    }
}

void DebugDraw::addText3D(const glm::dvec3& worldPos, std::string_view text, const glm::vec4& color,
                          float pixelScale)
{
    if (text.empty()) {
        return;
    }
    m_pending3dLabels.push_back(
        Pending3dLabel{glm::vec3(worldPos - m_cameraOrigin), std::string(text), color, pixelScale});
}

void DebugDraw::addText2D(float pixelX, float pixelY, std::string_view text, const glm::vec4& color,
                          float scale)
{
    appendGlyphQuads(pixelX, pixelY, text, color, scale);
}

void DebugDraw::appendGlyphQuads(float startX, float startY, std::string_view text,
                                 const glm::vec4& color, float scale)
{
    const float glyphW = 8.0f * scale;
    const float glyphH = 8.0f * scale;
    float curX = startX;
    float curY = startY;

    for (const char ch : text) {
        if (ch == '\n') {
            curX = startX;
            curY += glyphH + 2.0f * scale;
            continue;
        }
        const int code = static_cast<unsigned char>(ch);
        if (code < 32 || code > 126 || m_textVerts.size() + 6 > m_maxVertices) {
            curX += glyphW;
            continue;
        }
        const auto idx = static_cast<std::uint32_t>(code - 32);
        const std::uint32_t colPix = (idx % 16u) * 8u;
        const std::uint32_t rowPix = (idx / 16u) * 8u;
        const float u0 = static_cast<float>(colPix) / 128.0f;
        const float v0 = static_cast<float>(rowPix) / 64.0f;
        const float u1 = u0 + (8.0f / 128.0f);
        const float v1 = v0 + (8.0f / 64.0f);

        const float x0 = curX;
        const float y0 = curY;
        const float x1 = curX + glyphW;
        const float y1 = curY + glyphH;

        m_textVerts.push_back({{x0, y0}, {u0, v0}, color});
        m_textVerts.push_back({{x1, y0}, {u1, v0}, color});
        m_textVerts.push_back({{x1, y1}, {u1, v1}, color});
        m_textVerts.push_back({{x0, y0}, {u0, v0}, color});
        m_textVerts.push_back({{x1, y1}, {u1, v1}, color});
        m_textVerts.push_back({{x0, y1}, {u0, v1}, color});

        curX += glyphW;
    }
}

void DebugDraw::flush(rhi::ICommandList& cmd, const glm::mat4& cameraRelViewProj,
                      std::uint32_t viewportWidth, std::uint32_t viewportHeight)
{
    // Project 3D world labels into 2D screen quads
    for (const Pending3dLabel& lbl : m_pending3dLabels) {
        const glm::vec4 clip = cameraRelViewProj * glm::vec4(lbl.camRelPos, 1.0f);
        if (clip.w <= 1e-4f) {
            continue;
        }
        const glm::vec3 ndc = glm::vec3(clip) / clip.w;
        if (ndc.x < -1.1f || ndc.x > 1.1f || ndc.y < -1.1f || ndc.y > 1.1f || ndc.z > 1.0f) {
            continue;
        }
        const float sx = (ndc.x * 0.5f + 0.5f) * static_cast<float>(viewportWidth);
        const float sy = (1.0f - (ndc.y * 0.5f + 0.5f)) * static_cast<float>(viewportHeight);
        appendGlyphQuads(sx, sy, lbl.text, lbl.color, lbl.scale);
    }

    if (!m_lineVerts.empty()) {
        const std::size_t count = std::min(m_lineVerts.size(), m_maxVertices);
        m_lineVbo->upload(0, count * sizeof(DebugLineVert), m_lineVerts.data());
        cmd.bindPipeline(m_linePipe.get());
        cmd.setUniformMat4(m_lineShader->uniformLocation("uViewProj"), cameraRelViewProj);
        cmd.bindVertexBuffer(0, m_lineVbo.get(), 0, sizeof(DebugLineVert));
        cmd.draw(static_cast<std::uint32_t>(count));
    }

    if (!m_textVerts.empty()) {
        const std::size_t count = std::min(m_textVerts.size(), m_maxVertices);
        m_textVbo->upload(0, count * sizeof(DebugTextVert), m_textVerts.data());
        cmd.bindPipeline(m_textPipe.get());
        cmd.setUniformVec2(
            m_textShader->uniformLocation("uViewportSize"),
            glm::vec2(static_cast<float>(viewportWidth), static_cast<float>(viewportHeight)));
        cmd.bindTexture(0, m_fontAtlas.get(), m_fontSampler.get());
        cmd.bindVertexBuffer(0, m_textVbo.get(), 0, sizeof(DebugTextVert));
        cmd.draw(static_cast<std::uint32_t>(count));
    }
}

} // namespace ge::render
