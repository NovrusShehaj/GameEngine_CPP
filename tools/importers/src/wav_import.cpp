// tools/importers/src/wav_import.cpp
// RIFF/WAVE decoding into cooked 16-bit PCM (M4-02). Tools-only since M4-07
// (D-12): the runtime reads cooked .geaudio and never parses WAV.
#include "importers/wav_import.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace ge::assets
{

namespace
{

constexpr std::size_t kMaxStringLength = std::size_t{1024} * 1024u;

class BinaryWriter
{
public:
    void reserve(std::size_t cap)
    {
        m_bytes.reserve(cap);
    }

    void writeBytes(const void* data, std::size_t len)
    {
        if (len == 0) {
            return;
        }
        const auto* p = static_cast<const std::uint8_t*>(data);
        m_bytes.insert(m_bytes.end(), p, p + len);
    }

    void writeU8(std::uint8_t v)
    {
        m_bytes.push_back(v);
    }

    void writeU16(std::uint16_t v)
    {
        m_bytes.push_back(static_cast<std::uint8_t>(v & 0xFFu));
        m_bytes.push_back(static_cast<std::uint8_t>((static_cast<unsigned int>(v) >> 8u) & 0xFFu));
    }

    void writeU32(std::uint32_t v)
    {
        m_bytes.push_back(static_cast<std::uint8_t>(v & 0xFFu));
        m_bytes.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xFFu));
        m_bytes.push_back(static_cast<std::uint8_t>((v >> 16u) & 0xFFu));
        m_bytes.push_back(static_cast<std::uint8_t>((v >> 24u) & 0xFFu));
    }

    void writeI32(std::int32_t v)
    {
        writeU32(static_cast<std::uint32_t>(v));
    }

    void writeU64(std::uint64_t v)
    {
        for (unsigned int shift = 0; shift < 64u; shift += 8u) {
            m_bytes.push_back(static_cast<std::uint8_t>((v >> shift) & 0xFFu));
        }
    }

    void writeF32(float v)
    {
        if (v == 0.0f) {
            v = 0.0f;
        }
        std::uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(float));
        writeU32(bits);
    }

    void writeF64(double v)
    {
        if (v == 0.0) {
            v = 0.0;
        }
        std::uint64_t bits = 0;
        std::memcpy(&bits, &v, sizeof(double));
        writeU64(bits);
    }

    void writeVec2(const glm::vec2& v)
    {
        writeF32(v.x);
        writeF32(v.y);
    }

    void writeVec3(const glm::vec3& v)
    {
        writeF32(v.x);
        writeF32(v.y);
        writeF32(v.z);
    }

    void writeDVec3(const glm::dvec3& v)
    {
        writeF64(v.x);
        writeF64(v.y);
        writeF64(v.z);
    }

    void writeVec4(const glm::vec4& v)
    {
        writeF32(v.x);
        writeF32(v.y);
        writeF32(v.z);
        writeF32(v.w);
    }

    void writeQuat(const glm::quat& q)
    {
        writeF32(q.w);
        writeF32(q.x);
        writeF32(q.y);
        writeF32(q.z);
    }

    void writeGuid(const AssetGuid& g)
    {
        writeU64(g.hi);
        writeU64(g.lo);
    }

    void writeString(std::string_view sv)
    {
        writeU32(static_cast<std::uint32_t>(sv.size()));
        writeBytes(sv.data(), sv.size());
    }

    std::vector<std::uint8_t> take() noexcept
    {
        return std::move(m_bytes);
    }

private:
    std::vector<std::uint8_t> m_bytes;
};

class BinaryReader
{
public:
    explicit BinaryReader(std::span<const std::uint8_t> bytes) noexcept : m_bytes(bytes) {}

    std::size_t remaining() const noexcept
    {
        return m_offset <= m_bytes.size() ? (m_bytes.size() - m_offset) : 0;
    }

    bool readBytes(void* dst, std::size_t len) noexcept
    {
        if (remaining() < len) {
            return false;
        }
        if (len > 0) {
            std::memcpy(dst, m_bytes.data() + m_offset, len);
            m_offset += len;
        }
        return true;
    }

    bool readU8(std::uint8_t& out) noexcept
    {
        if (remaining() < 1) {
            return false;
        }
        out = m_bytes[m_offset++];
        return true;
    }

    bool readU16(std::uint16_t& out) noexcept
    {
        if (remaining() < 2) {
            return false;
        }
        out = static_cast<std::uint16_t>(m_bytes[m_offset]) |
              static_cast<std::uint16_t>(static_cast<std::uint16_t>(m_bytes[m_offset + 1]) << 8u);
        m_offset += 2;
        return true;
    }

    bool readU32(std::uint32_t& out) noexcept
    {
        if (remaining() < 4) {
            return false;
        }
        out = static_cast<std::uint32_t>(m_bytes[m_offset]) |
              (static_cast<std::uint32_t>(m_bytes[m_offset + 1]) << 8u) |
              (static_cast<std::uint32_t>(m_bytes[m_offset + 2]) << 16u) |
              (static_cast<std::uint32_t>(m_bytes[m_offset + 3]) << 24u);
        m_offset += 4;
        return true;
    }

    bool readI32(std::int32_t& out) noexcept
    {
        std::uint32_t u = 0;
        if (!readU32(u)) {
            return false;
        }
        out = static_cast<std::int32_t>(u);
        return true;
    }

    bool readU64(std::uint64_t& out) noexcept
    {
        if (remaining() < 8) {
            return false;
        }
        std::uint64_t v = 0;
        for (unsigned int i = 0; i < 8u; ++i) {
            v |= static_cast<std::uint64_t>(m_bytes[m_offset + i]) << (i * 8u);
        }
        m_offset += 8;
        out = v;
        return true;
    }

    bool readF32(float& out) noexcept
    {
        std::uint32_t bits = 0;
        if (!readU32(bits)) {
            return false;
        }
        std::memcpy(&out, &bits, sizeof(float));
        return std::isfinite(out);
    }

    bool readF64(double& out) noexcept
    {
        std::uint64_t bits = 0;
        if (!readU64(bits)) {
            return false;
        }
        std::memcpy(&out, &bits, sizeof(double));
        return std::isfinite(out);
    }

    bool readVec2(glm::vec2& out) noexcept
    {
        return readF32(out.x) && readF32(out.y);
    }

    bool readVec3(glm::vec3& out) noexcept
    {
        return readF32(out.x) && readF32(out.y) && readF32(out.z);
    }

    bool readDVec3(glm::dvec3& out) noexcept
    {
        return readF64(out.x) && readF64(out.y) && readF64(out.z);
    }

    bool readVec4(glm::vec4& out) noexcept
    {
        return readF32(out.x) && readF32(out.y) && readF32(out.z) && readF32(out.w);
    }

    bool readQuat(glm::quat& out) noexcept
    {
        return readF32(out.w) && readF32(out.x) && readF32(out.y) && readF32(out.z);
    }

    bool readGuid(AssetGuid& out) noexcept
    {
        return readU64(out.hi) && readU64(out.lo);
    }

    bool readString(std::string& out, std::size_t maxLen = kMaxStringLength)
    {
        std::uint32_t len = 0;
        if (!readU32(len) || len > maxLen || remaining() < len) {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(m_bytes.data() + m_offset), len);
        m_offset += len;
        return true;
    }

    bool readSubSpan(std::size_t len, std::span<const std::uint8_t>& outSpan) noexcept
    {
        if (remaining() < len) {
            return false;
        }
        outSpan = m_bytes.subspan(m_offset, len);
        m_offset += len;
        return true;
    }

private:
    std::span<const std::uint8_t> m_bytes;
    std::size_t m_offset = 0;
};

} // namespace

bool decodeWavToCookedAudio(std::span<const std::uint8_t> wavBytes, const AssetGuid& guid,
                            std::string name, bool stream, bool normalize, bool loop,
                            CookedAudioData& outAudio, std::string* outError)
{
    if (wavBytes.size() < 44) {
        if (outError != nullptr) {
            *outError = "WAV file truncated (< 44 bytes)";
        }
        return false;
    }

    BinaryReader r(wavBytes);
    char riff[4]{};
    std::uint32_t riffSize = 0;
    char wave[4]{};
    if (!r.readBytes(riff, 4) || !r.readU32(riffSize) || !r.readBytes(wave, 4) ||
        std::memcmp(riff, "RIFF", 4) != 0 || std::memcmp(wave, "WAVE", 4) != 0) {
        if (outError != nullptr) {
            *outError = "Invalid RIFF/WAVE header";
        }
        return false;
    }
    (void)riffSize;

    bool hasFmt = false;
    bool hasData = false;
    std::uint16_t audioFormat = 0;
    std::uint16_t numChannels = 0;
    std::uint32_t sampleRate = 0;
    std::uint16_t bitsPerSample = 0;
    std::span<const std::uint8_t> dataChunk{};

    while (r.remaining() >= 8) {
        char chunkId[4]{};
        std::uint32_t chunkSize = 0;
        if (!r.readBytes(chunkId, 4) || !r.readU32(chunkSize)) {
            break;
        }
        if (r.remaining() < chunkSize) {
            if (outError != nullptr) {
                *outError = "Truncated RIFF chunk in WAV";
            }
            return false;
        }
        std::span<const std::uint8_t> chunkBytes{};
        r.readSubSpan(chunkSize, chunkBytes);
        if ((chunkSize & 1u) != 0u && r.remaining() >= 1u) {
            std::uint8_t pad = 0;
            r.readU8(pad);
        }

        if (std::memcmp(chunkId, "fmt ", 4) == 0) {
            if (chunkBytes.size() < 16) {
                if (outError != nullptr) {
                    *outError = "WAV fmt chunk smaller than 16 bytes";
                }
                return false;
            }
            BinaryReader fr(chunkBytes);
            std::uint32_t byteRate = 0;
            std::uint16_t blockAlign = 0;
            fr.readU16(audioFormat);
            fr.readU16(numChannels);
            fr.readU32(sampleRate);
            fr.readU32(byteRate);
            fr.readU16(blockAlign);
            fr.readU16(bitsPerSample);
            (void)byteRate;
            (void)blockAlign;
            hasFmt = true;
        } else if (std::memcmp(chunkId, "data", 4) == 0) {
            dataChunk = chunkBytes;
            hasData = true;
        }
    }

    if (!hasFmt || !hasData || numChannels == 0 || numChannels > 16 || sampleRate == 0) {
        if (outError != nullptr) {
            *outError = "Missing valid fmt or data chunk in WAV";
        }
        return false;
    }

    std::vector<float> floatSamples;
    if (audioFormat == 1u) {
        // PCM integer
        if (bitsPerSample == 8u) {
            floatSamples.resize(dataChunk.size());
            for (std::size_t i = 0; i < dataChunk.size(); ++i) {
                floatSamples[i] = (static_cast<float>(dataChunk[i]) - 128.0f) / 128.0f;
            }
        } else if (bitsPerSample == 16u) {
            if ((dataChunk.size() % 2u) != 0u) {
                if (outError != nullptr) {
                    *outError = "Unaligned 16-bit WAV data chunk";
                }
                return false;
            }
            const std::size_t count = dataChunk.size() / 2u;
            floatSamples.resize(count);
            for (std::size_t i = 0; i < count; ++i) {
                const auto u = static_cast<std::uint16_t>(
                    static_cast<std::uint16_t>(dataChunk[i * 2]) |
                    static_cast<std::uint16_t>(static_cast<std::uint16_t>(dataChunk[i * 2 + 1])
                                               << 8u));
                const auto s = static_cast<std::int16_t>(u);
                floatSamples[i] = static_cast<float>(s) / 32768.0f;
            }
        } else if (bitsPerSample == 24u) {
            if ((dataChunk.size() % 3u) != 0u) {
                if (outError != nullptr) {
                    *outError = "Unaligned 24-bit WAV data chunk";
                }
                return false;
            }
            const std::size_t count = dataChunk.size() / 3u;
            floatSamples.resize(count);
            for (std::size_t i = 0; i < count; ++i) {
                std::uint32_t u = static_cast<std::uint32_t>(dataChunk[i * 3]) |
                                  (static_cast<std::uint32_t>(dataChunk[i * 3 + 1]) << 8u) |
                                  (static_cast<std::uint32_t>(dataChunk[i * 3 + 2]) << 16u);
                if ((u & 0x800000u) != 0u) {
                    u |= 0xFF000000u;
                }
                const auto v = static_cast<std::int32_t>(u);
                floatSamples[i] = static_cast<float>(v) / 8388608.0f;
            }
        } else if (bitsPerSample == 32u) {
            if ((dataChunk.size() % 4u) != 0u) {
                return false;
            }
            const std::size_t count = dataChunk.size() / 4u;
            floatSamples.resize(count);
            BinaryReader dr(dataChunk);
            for (std::size_t i = 0; i < count; ++i) {
                std::int32_t s = 0;
                dr.readI32(s);
                floatSamples[i] = static_cast<float>(static_cast<double>(s) / 2147483648.0);
            }
        } else {
            if (outError != nullptr) {
                *outError = "Unsupported PCM bit depth in WAV: " + std::to_string(bitsPerSample);
            }
            return false;
        }
    } else if (audioFormat == 3u && bitsPerSample == 32u) {
        // IEEE 32-bit float
        if ((dataChunk.size() % 4u) != 0u) {
            return false;
        }
        const std::size_t count = dataChunk.size() / 4u;
        floatSamples.resize(count);
        BinaryReader dr(dataChunk);
        for (std::size_t i = 0; i < count; ++i) {
            float f = 0.0f;
            if (!dr.readF32(f)) {
                if (outError != nullptr) {
                    *outError = "Non-finite float sample in WAV";
                }
                return false;
            }
            floatSamples[i] = std::clamp(f, -1.0f, 1.0f);
        }
    } else {
        if (outError != nullptr) {
            *outError = "Unsupported WAV format tag " + std::to_string(audioFormat);
        }
        return false;
    }

    if ((floatSamples.size() % numChannels) != 0u) {
        if (outError != nullptr) {
            *outError = "WAV sample count is not a multiple of channel count";
        }
        return false;
    }

    float peak = 0.0f;
    for (const float s : floatSamples) {
        peak = std::max(peak, std::abs(s));
    }

    const float gain = (normalize && peak > 1e-5f) ? (0.98f / peak) : 1.0f;
    if (normalize && peak > 1e-5f) {
        peak = std::min(1.0f, peak * gain);
    }

    CookedAudioData cooked{};
    cooked.guid = guid;
    cooked.name = std::move(name);
    cooked.sampleRate = sampleRate;
    cooked.channels = numChannels;
    cooked.bitsPerSample = 16;
    cooked.stream = stream;
    cooked.loop = loop;
    cooked.peakAmplitude = peak;
    cooked.samples.resize(floatSamples.size());
    for (std::size_t i = 0; i < floatSamples.size(); ++i) {
        const float scaled = std::clamp(floatSamples[i] * gain, -1.0f, 1.0f);
        const long quantized = std::lround(scaled * 32767.0f);
        cooked.samples[i] = static_cast<std::int16_t>(std::clamp<long>(quantized, -32768L, 32767L));
    }
    const double frames = static_cast<double>(cooked.frameCount());
    cooked.durationSeconds = static_cast<float>(frames / static_cast<double>(sampleRate));

    outAudio = std::move(cooked);
    return true;
}

std::vector<std::uint8_t> encodePcm16ToWav(std::uint32_t sampleRate, std::uint16_t channels,
                                           std::span<const std::int16_t> pcmSamples,
                                           std::string_view optionalListTag)
{
    const std::uint32_t dataBytes = static_cast<std::uint32_t>(pcmSamples.size() * 2u);
    const std::uint32_t listPayloadBytes =
        optionalListTag.empty() ? 0u : static_cast<std::uint32_t>(optionalListTag.size());
    const std::uint32_t listPadded = listPayloadBytes + (listPayloadBytes & 1u);
    const std::uint32_t listChunkTotal = optionalListTag.empty() ? 0u : (8u + listPadded);
    const std::uint32_t riffChunkSize = 4u + (8u + 16u) + listChunkTotal + (8u + dataBytes);

    BinaryWriter w;
    w.reserve(8u + riffChunkSize);
    w.writeBytes("RIFF", 4);
    w.writeU32(riffChunkSize);
    w.writeBytes("WAVE", 4);

    w.writeBytes("fmt ", 4);
    w.writeU32(16u);
    w.writeU16(1u); // PCM
    w.writeU16(channels);
    w.writeU32(sampleRate);
    w.writeU32(sampleRate * channels * 2u);
    w.writeU16(static_cast<std::uint16_t>(channels * 2u));
    w.writeU16(16u);

    if (!optionalListTag.empty()) {
        w.writeBytes("JUNK", 4);
        w.writeU32(listPayloadBytes);
        w.writeBytes(optionalListTag.data(), optionalListTag.size());
        if ((listPayloadBytes & 1u) != 0u) {
            w.writeU8(0u);
        }
    }

    w.writeBytes("data", 4);
    w.writeU32(dataBytes);
    for (const std::int16_t s : pcmSamples) {
        w.writeU16(static_cast<std::uint16_t>(s));
    }
    return w.take();
}

} // namespace ge::assets
