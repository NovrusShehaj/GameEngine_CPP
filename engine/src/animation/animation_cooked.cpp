// engine/src/animation/animation_cooked.cpp
// Runtime construction of ozz skeletons and clips from cooked payloads (R5-01).
//
// M5-04 could only build these objects through `tools/importers`, which is on
// the tools side of the D-12 boundary, so a shipped game could not construct an
// animation at all. This file is the runtime half: it takes the engine's own
// data, validates it, and feeds ozz's *runtime* `Skeleton::Load` /
// `Animation::Load` an archive image that it encodes itself.
//
// Why encode an ozz archive instead of calling the offline builders: the
// builders optimize keyframes, insert iframes and rewrite the first and last
// keys. A runtime that re-derived that layout would duplicate the whole
// optimizer. Serializing a minimal, self-consistent animation (one keyframe per
// padded track per sample, zero iframes, identity-pose entries for the padding
// tracks) is the small, auditable subset of that format which the sampler reads,
// and the sampler is the only ozz code the runtime then depends on.
//
// The keyframe quantization itself (half-precision float3, a 3-component
// quaternion with the largest component rebuilt) is reproduced below from ozz's
// public keyframe description, because the sampler decompresses exactly that.

#include "animation/skeleton.h"

#include "animation_internal.h"

#include <ozz/animation/runtime/animation.h>
#include <ozz/animation/runtime/skeleton.h>
#include <ozz/base/endianness.h>
#include <ozz/base/io/archive.h>
#include <ozz/base/io/stream.h>
#include <ozz/base/maths/math_archive.h>
#include <ozz/base/maths/simd_math.h>
#include <ozz/base/maths/soa_math_archive.h>
#include <ozz/base/maths/soa_transform.h>

#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace ge::animation
{
namespace
{

// A read-only or append-only byte stream for ozz's archives. ozz's own
// `memory_stream.h` is a private header of its sample framework, so the runtime
// carries its own three-method implementation.
class MemoryStream final : public ozz::io::Stream
{
public:
    explicit MemoryStream(std::vector<std::uint8_t>& buffer) noexcept : m_buffer(&buffer) {}

    MemoryStream(const std::uint8_t* data, std::size_t size) noexcept
        : m_data(data), m_size(size), m_readOnly(true)
    {
    }

    bool opened() const override
    {
        return m_readOnly ? (m_data != nullptr) : (m_buffer != nullptr);
    }

    std::size_t Read(void* buffer, std::size_t size) override
    {
        if (m_readOnly) {
            const std::size_t available = m_offset <= m_size ? (m_size - m_offset) : 0;
            const std::size_t toRead = size < available ? size : available;
            if (toRead > 0) {
                std::memcpy(buffer, m_data + m_offset, toRead);
                m_offset += toRead;
            }
            return toRead;
        }
        if (m_buffer == nullptr) {
            return 0;
        }
        const std::size_t available =
            m_offset <= m_buffer->size() ? (m_buffer->size() - m_offset) : 0;
        const std::size_t toRead = size < available ? size : available;
        if (toRead > 0) {
            std::memcpy(buffer, m_buffer->data() + m_offset, toRead);
            m_offset += toRead;
        }
        return toRead;
    }

    std::size_t Write(const void* buffer, std::size_t size) override
    {
        if (m_readOnly || m_buffer == nullptr) {
            return 0;
        }
        if (m_offset + size > m_buffer->size()) {
            m_buffer->resize(m_offset + size);
        }
        std::memcpy(m_buffer->data() + m_offset, buffer, size);
        m_offset += size;
        return size;
    }

    int Seek(int offset, Origin origin) override
    {
        const std::int64_t size = static_cast<std::int64_t>(m_readOnly ? m_size : m_buffer->size());
        std::int64_t base = 0;
        switch (origin) {
        case kCurrent:
            base = static_cast<std::int64_t>(m_offset);
            break;
        case kEnd:
            base = size;
            break;
        case kSet:
        default:
            base = 0;
            break;
        }
        const std::int64_t target = base + offset;
        if (target < 0 || target > size) {
            return -1;
        }
        m_offset = static_cast<std::size_t>(target);
        return 0;
    }

    int Tell() const override
    {
        return m_offset <= static_cast<std::size_t>(std::numeric_limits<int>::max())
                   ? static_cast<int>(m_offset)
                   : -1;
    }

    std::size_t Size() const override
    {
        return m_readOnly ? m_size : m_buffer->size();
    }

private:
    std::vector<std::uint8_t>* m_buffer = nullptr;
    const std::uint8_t* m_data = nullptr;
    std::size_t m_size = 0;
    std::size_t m_offset = 0;
    bool m_readOnly = false;
};

// What both builders need to know about an ozz object before they encode it:
// ozz's archive format is versioned and tagged, and `Load` rejects anything
// else, so the constants are asserted here rather than discovered at runtime.
//
// `Skeleton` is OZZ_IO_TYPE_TAG("ozz-skeleton", ...) version 2 and `Animation`
// is version 7 in ozz-animation 0.17.0 (the pinned version). A different ozz
// would have to change these and the layouts below, which is why the pinned
// dependency and this file move together.
constexpr std::uint32_t kOzzSkeletonVersion = 2;
constexpr std::uint32_t kOzzAnimationVersion = 7;
constexpr char kOzzSkeletonTag[] = "ozz-skeleton";
constexpr char kOzzAnimationTag[] = "ozz-animation";

// ozz encodes the archive endianness as the first byte. An IArchive reads it
// and converts every primitive that follows, so the runtime always writes
// little-endian and lets ozz handle a big-endian host.
constexpr ozz::Endianness kArchiveEndianness = ozz::Endianness::kLittleEndian;

// ozz stores both keyframe types as three 16-bit words (`animation_keyframe.h`,
// which is private). The widths are what the archive layout depends on.
//
// A named struct rather than `std::uint16_t[3]`, because a C array is not a
// valid `std::vector` element type: libstdc++ accepts it and MSVC's `_Ty (*)`
// return from `std::addressof` does not compile.
struct KeyframeWords {
    std::uint16_t values[3];
};
static_assert(sizeof(KeyframeWords) == 6, "ozz keyframes are three 16-bit words");

// ozz quantizes the three smallest quaternion components to 15 bits each and
// rebuilds the largest from the unit-length constraint.
constexpr int kOzzQuatBits = 15;
constexpr int kOzzQuatScale = (1 << kOzzQuatBits) - 1;
constexpr float kOzzQuatfScale = 1.0f * static_cast<float>(kOzzQuatScale);
constexpr float kSqrt2 = 1.4142135623730951f;
constexpr float kSqrt2Half = 0.7071067811865476f;

void compressFloat3(float x, float y, float z, KeyframeWords& out)
{
    out.values[0] = ozz::math::FloatToHalf(x);
    out.values[1] = ozz::math::FloatToHalf(y);
    out.values[2] = ozz::math::FloatToHalf(z);
}

// Reproduces ozz's `CompressQuaternion` (animation_builder.cc): find the largest
// component, quantize the other three, and pack the largest index plus its sign.
void compressQuaternion(const glm::quat& q, KeyframeWords& out)
{
    const float components[4] = {q.x, q.y, q.z, q.w};
    int largest = 0;
    for (int i = 1; i < 4; ++i) {
        if (std::abs(components[i]) > std::abs(components[largest])) {
            largest = i;
        }
    }

    const float scale = kOzzQuatfScale / kSqrt2;
    constexpr float kOffset = -kSqrt2Half;
    constexpr int kMapping[4][3] = {{1, 2, 3}, {0, 2, 3}, {0, 1, 3}, {0, 1, 2}};
    const int* map = kMapping[largest];
    int quantized[3];
    for (int c = 0; c < 3; ++c) {
        // A malformed clip can carry a component far outside [-1, 1]; the cast
        // has to be clamped before it, not after, or the conversion itself is
        // undefined (and the fuzzer found exactly that).
        const float scaled = (components[map[c]] - kOffset) * scale + 0.5f;
        if (!(scaled > 0.0f)) {
            quantized[c] = 0;
        } else if (scaled >= static_cast<float>(kOzzQuatScale)) {
            quantized[c] = kOzzQuatScale;
        } else {
            quantized[c] = static_cast<int>(scaled);
        }
    }

    // pack(): largest (2b) | sign (1b) | three 15b components.
    const int sign = components[largest] < 0.0f ? 1 : 0;
    const std::uint64_t packed = static_cast<std::uint64_t>(largest & 0x3) |
                                 (static_cast<std::uint64_t>(sign & 0x1) << 2) |
                                 (static_cast<std::uint64_t>(quantized[0] & 0x7fff) << 3) |
                                 (static_cast<std::uint64_t>(quantized[1] & 0x7fff) << 18) |
                                 (static_cast<std::uint64_t>(quantized[2]) & 0x7fffull) << 33;
    out.values[0] = static_cast<std::uint16_t>(packed & 0xffffu);
    out.values[1] = static_cast<std::uint16_t>((packed >> 16) & 0xffffu);
    out.values[2] = static_cast<std::uint16_t>((packed >> 32) & 0xffffu);
}

// Builds the ozz skeleton archive image for `data`.
bool encodeSkeletonArchive(const SkeletonData& data, std::vector<std::uint8_t>& outArchive,
                           std::string* outError)
{
    const std::size_t jointCount = data.jointCount();
    if (jointCount == 0) {
        if (outError != nullptr) {
            *outError = "skeleton has no joints";
        }
        return false;
    }
    if (jointCount > static_cast<std::size_t>(ozz::animation::Skeleton::kMaxJoints)) {
        if (outError != nullptr) {
            *outError = "skeleton exceeds ozz's joint limit";
        }
        return false;
    }

    // The hierarchy must be depth-first with exactly one root: ozz's sampler
    // relies on it, and so does every model-space pass in AnimationPlayer.
    std::size_t rootCount = 0;
    for (std::size_t i = 0; i < jointCount; ++i) {
        const std::int16_t parent = data.jointParents[i];
        if (parent == -1) {
            ++rootCount;
        } else if (parent < 0 || static_cast<std::size_t>(parent) >= i) {
            if (outError != nullptr) {
                *outError = "joint " + std::to_string(i) + " has parent " + std::to_string(parent) +
                            ", which does not precede it";
            }
            return false;
        }
    }
    if (rootCount != 1) {
        if (outError != nullptr) {
            *outError =
                "skeleton must have exactly one root joint, found " + std::to_string(rootCount);
        }
        return false;
    }

    outArchive.clear();
    MemoryStream stream(outArchive);
    ozz::io::OArchive archive(&stream, kArchiveEndianness);

    // Tag and version, as OArchive::operator<< writes them.
    archive.SaveBinary(kOzzSkeletonTag, sizeof(kOzzSkeletonTag));
    archive << kOzzSkeletonVersion;

    archive << static_cast<std::int32_t>(jointCount);
    std::size_t charsCount = 0;
    for (const std::string& name : data.jointNames) {
        charsCount += name.size() + 1;
    }
    archive << static_cast<std::int32_t>(charsCount);
    for (const std::string& name : data.jointNames) {
        archive.SaveBinary(name.c_str(), name.size() + 1);
    }
    archive << ozz::io::MakeArray(data.jointParents.data(), jointCount);

    // Rest poses are SoA: four joints per element, in joint order.
    const std::size_t soaCount = (jointCount + 3) / 4;
    std::vector<ozz::math::SoaTransform> restPoses(soaCount);
    for (std::size_t soa = 0; soa < soaCount; ++soa) {
        ozz::math::SoaTransform& transform = restPoses[soa];
        alignas(16) float tx[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        alignas(16) float ty[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        alignas(16) float tz[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        alignas(16) float rx[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        alignas(16) float ry[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        alignas(16) float rz[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        alignas(16) float rw[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        alignas(16) float sx[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        alignas(16) float sy[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        alignas(16) float sz[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        for (std::size_t lane = 0; lane < 4; ++lane) {
            const std::size_t joint = soa * 4 + lane;
            if (joint >= jointCount) {
                // Padding lanes hold the identity so an unanimated lane cannot
                // leak a NaN into a SIMD operation.
                continue;
            }
            const JointTransform& pose = data.restPoses[joint];
            tx[lane] = pose.translation.x;
            ty[lane] = pose.translation.y;
            tz[lane] = pose.translation.z;
            rx[lane] = pose.rotation.x;
            ry[lane] = pose.rotation.y;
            rz[lane] = pose.rotation.z;
            rw[lane] = pose.rotation.w;
            sx[lane] = pose.scale.x;
            sy[lane] = pose.scale.y;
            sz[lane] = pose.scale.z;
        }
        transform.translation.x = ozz::math::simd_float4::Load(tx[0], tx[1], tx[2], tx[3]);
        transform.translation.y = ozz::math::simd_float4::Load(ty[0], ty[1], ty[2], ty[3]);
        transform.translation.z = ozz::math::simd_float4::Load(tz[0], tz[1], tz[2], tz[3]);
        transform.rotation.x = ozz::math::simd_float4::Load(rx[0], rx[1], rx[2], rx[3]);
        transform.rotation.y = ozz::math::simd_float4::Load(ry[0], ry[1], ry[2], ry[3]);
        transform.rotation.z = ozz::math::simd_float4::Load(rz[0], rz[1], rz[2], rz[3]);
        transform.rotation.w = ozz::math::simd_float4::Load(rw[0], rw[1], rw[2], rw[3]);
        transform.scale.x = ozz::math::simd_float4::Load(sx[0], sx[1], sx[2], sx[3]);
        transform.scale.y = ozz::math::simd_float4::Load(sy[0], sy[1], sy[2], sy[3]);
        transform.scale.z = ozz::math::simd_float4::Load(sz[0], sz[1], sz[2], sz[3]);
    }
    // SoaTransform's archive `Extern` lives in `soa_math_archive.h`.
    for (const ozz::math::SoaTransform& transform : restPoses) {
        archive << transform;
    }
    return true;
}

// Encodes the animation archive image.
//
// The layout ozz's sampler reads is:
//   duration, num_tracks, name, timepoints (ratios, 0..1), then for each of the
//   three channels: every key's ratio index, every key's previous offset, the
//   iframe tables, the iframe interval, and finally every key's compressed value.
//   Keys are sorted by time and then by track.
//
// Two properties of ozz's own builder matter here:
//  * Tracks are padded to a multiple of four (`num_soa_tracks`), with identity
//    keys added for the padding tracks. The sampler's cache walk assumes at
//    least two keys per padded track.
//  * `timepoints` holds *ratios* (time / duration), not seconds.
//
// Every padded track carries every sample, so no track is ever missing a key and
// no `previouses` offset exceeds the padded track count. Iframes are omitted: the
// sampler then walks from the first two key sets, which is exactly the linear
// path this encoding needs.
//
// Values use ozz's own keyframe encoding (half-precision float3 for translation
// and scale, a 3-component quantized quaternion with the largest component
// rebuilt), because that is what the sampler decompresses. The compression is
// reproduced here from ozz's keyframe description rather than reusing the
// offline builder, which is tools-only (D-12).
bool encodeAnimationArchive(const ClipData& data, std::vector<std::uint8_t>& outArchive,
                            std::string* outError)
{
    const std::size_t trackCount = data.jointCount;
    const std::size_t sampleCount = data.sampleCount;
    if (trackCount == 0 || sampleCount < 2) {
        if (outError != nullptr) {
            *outError = "a clip needs at least one joint and two samples";
        }
        return false;
    }
    if (trackCount > static_cast<std::size_t>(ozz::animation::Skeleton::kMaxJoints)) {
        if (outError != nullptr) {
            *outError = "clip exceeds ozz's joint limit";
        }
        return false;
    }
    if (sampleCount > std::numeric_limits<std::uint16_t>::max()) {
        if (outError != nullptr) {
            *outError = "clip exceeds ozz's timepoint limit";
        }
        return false;
    }
    if (!(data.duration > 0.0f) || !(data.sampleRate > 0.0f)) {
        if (outError != nullptr) {
            *outError = "clip duration and sample rate must be positive";
        }
        return false;
    }

    // ozz's skeleton and animation both round the track count up to a multiple of
    // four; the padding tracks are unanimated and hold the identity transform.
    const std::size_t soaTracks = ((trackCount + 3) / 4) * 4;

    // Timepoints are ratios, evenly spaced because the clip is a fixed-rate
    // sampling. The last one is exactly 1 so ratio 1.0 lands on the last key.
    std::vector<float> timepoints(sampleCount);
    for (std::size_t sample = 0; sample < sampleCount; ++sample) {
        timepoints[sample] = sampleCount > 1
                                 ? static_cast<float>(sample) / static_cast<float>(sampleCount - 1)
                                 : 0.0f;
    }
    timepoints[sampleCount - 1] = 1.0f;

    const std::size_t keyCount = soaTracks * sampleCount;
    std::vector<std::uint16_t> ratios(keyCount);
    std::vector<std::uint16_t> previouses(keyCount, 0);
    // Three 16-bit words each: ozz's on-disk keyframe width.
    std::vector<KeyframeWords> translationKeys(keyCount);
    std::vector<KeyframeWords> rotationKeys(keyCount);
    std::vector<KeyframeWords> scaleKeys(keyCount);

    for (std::size_t sample = 0; sample < sampleCount; ++sample) {
        for (std::size_t track = 0; track < soaTracks; ++track) {
            // Sorted by time, then track: index = sample * soaTracks + track.
            const std::size_t key = sample * soaTracks + track;
            ratios[key] = static_cast<std::uint16_t>(sample);
            // Distance back to this track's previous key, which for every sample
            // after the first is exactly `soaTracks`.
            previouses[key] = sample == 0 ? 0u : static_cast<std::uint16_t>(soaTracks);

            if (track >= trackCount) {
                // Padding track: identity pose for the whole clip.
                compressFloat3(0.0f, 0.0f, 0.0f, translationKeys[key]);
                compressFloat3(1.0f, 1.0f, 1.0f, scaleKeys[key]);
                compressQuaternion(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), rotationKeys[key]);
                continue;
            }
            const std::size_t source = track * sampleCount + sample;
            const glm::vec3& t = data.translations[source];
            const glm::vec3& s = data.scales[source];
            compressFloat3(t.x, t.y, t.z, translationKeys[key]);
            compressFloat3(s.x, s.y, s.z, scaleKeys[key]);
            compressQuaternion(data.rotations[source], rotationKeys[key]);
        }
    }

    outArchive.clear();
    MemoryStream stream(outArchive);
    ozz::io::OArchive archive(&stream, kArchiveEndianness);

    // Tag and version, as OArchive::operator<< writes them.
    archive.SaveBinary(kOzzAnimationTag, sizeof(kOzzAnimationTag));
    archive << kOzzAnimationVersion;

    archive << data.duration;
    archive << static_cast<std::uint32_t>(trackCount);
    const std::uint32_t nameLength = static_cast<std::uint32_t>(data.name.size());
    archive << nameLength;
    archive << static_cast<std::uint32_t>(timepoints.size());
    archive << static_cast<std::uint32_t>(translationKeys.size());
    archive << static_cast<std::uint32_t>(rotationKeys.size());
    archive << static_cast<std::uint32_t>(scaleKeys.size());
    // No iframes for any of the three channels (entries and desc offsets).
    for (int channel = 0; channel < 6; ++channel) {
        archive << std::uint32_t{0};
    }
    if (nameLength > 0) {
        archive.SaveBinary(data.name.data(), nameLength);
    }
    archive << ozz::io::MakeArray(timepoints.data(), timepoints.size());

    // Ratios are 8-bit when the clip has at most 255 timepoints and 16-bit
    // otherwise; ozz sizes the array from the timepoint count.
    const bool narrowRatios = timepoints.size() <= 255u;
    const auto writeChannel = [&](const std::vector<KeyframeWords>& keys) {
        for (const std::uint16_t ratio : ratios) {
            if (narrowRatios) {
                archive << static_cast<std::uint8_t>(ratio);
            } else {
                archive << ratio;
            }
        }
        for (const std::uint16_t previous : previouses) {
            archive << previous;
        }
        // No iframe entries and no iframe desc entries; the interval is unused
        // when both tables are empty.
        const float iframeInterval = 0.0f;
        archive << iframeInterval;
        // Keyframe values are three 16-bit words. ozz's own `Extern`
        // specializations for them write exactly that (they are not versionable
        // and untagged), and writing the words through the primitive operator
        // keeps the archive's endianness conversion working.
        for (const KeyframeWords& key : keys) {
            archive << key.values[0];
            archive << key.values[1];
            archive << key.values[2];
        }
    };
    writeChannel(translationKeys);
    writeChannel(rotationKeys);
    writeChannel(scaleKeys);
    return true;
}

} // namespace

SkeletonPtr buildSkeletonFromCooked(const SkeletonData& data, std::string* outError)
{
    if (!data.valid()) {
        if (outError != nullptr) {
            *outError = "skeleton data is inconsistent (names, parents and rest poses must match)";
        }
        return nullptr;
    }
    std::vector<std::uint8_t> archiveBytes;
    if (!encodeSkeletonArchive(data, archiveBytes, outError)) {
        return nullptr;
    }

    auto skeleton = std::make_shared<Skeleton>(data);
    MemoryStream stream(archiveBytes.data(), archiveBytes.size());
    ozz::io::IArchive archive(&stream);
    archive >> skeleton->m_impl->skeleton;
    if (skeleton->m_impl->skeleton.num_joints() != static_cast<int>(data.jointCount())) {
        if (outError != nullptr) {
            *outError = "ozz rejected the cooked skeleton archive";
        }
        return nullptr;
    }
    return skeleton;
}

ClipPtr buildClipFromCooked(const ClipData& data, const Skeleton& skeleton, std::string* outError)
{
    if (!data.valid()) {
        if (outError != nullptr) {
            *outError = "clip data is inconsistent (track sizes do not match joint/sample counts)";
        }
        return nullptr;
    }
    if (data.jointCount != skeleton.jointCount()) {
        if (outError != nullptr) {
            *outError = "clip has " + std::to_string(data.jointCount) +
                        " joints but the skeleton has " + std::to_string(skeleton.jointCount());
        }
        return nullptr;
    }
    std::vector<std::uint8_t> archiveBytes;
    if (!encodeAnimationArchive(data, archiveBytes, outError)) {
        return nullptr;
    }

    auto clip = std::make_shared<Clip>(data);
    MemoryStream stream(archiveBytes.data(), archiveBytes.size());
    ozz::io::IArchive archive(&stream);
    archive >> clip->m_impl->animation;
    if (clip->m_impl->animation.num_tracks() != static_cast<int>(data.jointCount)) {
        if (outError != nullptr) {
            *outError = "ozz rejected the cooked clip archive";
        }
        return nullptr;
    }
    return clip;
}

} // namespace ge::animation
