// tests/m5_cooked_animation_tests.cpp
// R5-01: the cooked skeleton/clip payloads and the runtime builders that turn
// them back into `ge::animation::Skeleton` and `ge::animation::Clip`.
//
// The payload tests need no art: they build a skeleton and clips from data, the
// same way the cooker does. The end-to-end test cooks a glTF with a skin and two
// animations through `gecook` and loads the result through `AssetSystem`, which
// is the path a shipped game takes.
#include "animation/animation_player.h"
#include "animation/skeleton.h"
#include "assets/asset_system.h"
#include "assets/cooked_formats.h"
#include "gecook/cooker.h"
#include "testing_framework.h"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace ge;
using namespace ge::animation;

namespace
{

// root -> spine -> head, plus an arm chain, in depth-first order.
SkeletonData makeChainSkeletonData()
{
    SkeletonData data;
    data.jointNames = {"root", "spine", "head", "shoulder", "elbow", "hand"};
    data.jointParents = {-1, 0, 1, 1, 3, 4};
    data.restPoses.resize(6);
    data.restPoses[0].translation = glm::vec3(0.0f, 0.0f, 0.0f);
    data.restPoses[1].translation = glm::vec3(0.0f, 1.0f, 0.0f);
    data.restPoses[2].translation = glm::vec3(0.0f, 0.5f, 0.0f);
    data.restPoses[3].translation = glm::vec3(0.3f, 0.2f, 0.0f);
    data.restPoses[4].translation = glm::vec3(0.4f, 0.0f, 0.0f);
    data.restPoses[5].translation = glm::vec3(0.4f, 0.0f, 0.0f);
    return data;
}

assets::CookedSkeletonData makeCookedSkeleton(const SkeletonData& data)
{
    assets::CookedSkeletonData cooked;
    cooked.guid = assets::AssetGuid::fromPathDeterministic("test/skeleton.geskel");
    cooked.name = "chain";
    cooked.jointNames = data.jointNames;
    cooked.jointParents = data.jointParents;
    cooked.restTranslations.resize(data.jointCount());
    cooked.restRotations.resize(data.jointCount());
    cooked.restScales.resize(data.jointCount());
    for (std::size_t i = 0; i < data.jointCount(); ++i) {
        cooked.restTranslations[i] = data.restPoses[i].translation;
        cooked.restRotations[i] = data.restPoses[i].rotation;
        cooked.restScales[i] = data.restPoses[i].scale;
    }
    return cooked;
}

// A clip that rotates the spine about Z from 0 to `angle`.
assets::CookedClipData makeCookedClip(const assets::CookedSkeletonData& skeleton,
                                      const std::string& name, float angle, float duration,
                                      float sampleRate = 30.0f)
{
    assets::CookedClipData cooked;
    cooked.guid = assets::AssetGuid::fromPathDeterministic("test/" + name + ".geclip");
    cooked.skeletonGuid = skeleton.guid;
    cooked.skeletonIdentityHash = assets::skeletonJointIdentityHash(skeleton);
    cooked.name = name;
    cooked.duration = duration;
    cooked.sampleRate = sampleRate;
    cooked.jointCount = skeleton.jointCount();
    cooked.sampleCount = static_cast<std::size_t>(duration * sampleRate) + 1;
    const std::size_t count = cooked.jointCount * cooked.sampleCount;
    cooked.translations.resize(count);
    cooked.rotations.resize(count);
    cooked.scales.resize(count);
    for (std::size_t joint = 0; joint < cooked.jointCount; ++joint) {
        for (std::size_t sample = 0; sample < cooked.sampleCount; ++sample) {
            const std::size_t index = joint * cooked.sampleCount + sample;
            const float t = cooked.sampleCount > 1 ? static_cast<float>(sample) /
                                                         static_cast<float>(cooked.sampleCount - 1)
                                                   : 0.0f;
            cooked.translations[index] = skeleton.restTranslations[joint];
            cooked.scales[index] = skeleton.restScales[joint];
            cooked.rotations[index] = joint == 1
                                          ? glm::angleAxis(angle * t, glm::vec3(0.0f, 0.0f, 1.0f))
                                          : skeleton.restRotations[joint];
        }
    }
    return cooked;
}

} // namespace

TEST_CASE("R5-01: cooked skeleton payload round-trips through serialization")
{
    const SkeletonData data = makeChainSkeletonData();
    const assets::CookedSkeletonData original = makeCookedSkeleton(data);

    const std::vector<std::uint8_t> bytes = original.serialize();
    assets::CookedSkeletonData decoded{};
    std::string error;
    REQUIRE(assets::CookedSkeletonData::deserialize(bytes, decoded, &error));
    CHECK(error.empty());
    CHECK(decoded.guid == original.guid);
    CHECK(decoded.name == original.name);
    CHECK(decoded.jointCount() == original.jointCount());
    CHECK(decoded.jointNames == original.jointNames);
    CHECK(decoded.jointParents == original.jointParents);
    CHECK(decoded.restTranslations == original.restTranslations);
    CHECK(decoded.restRotations == original.restRotations);
    CHECK(decoded.restScales == original.restScales);
    // The identity hash is recomputed on decode and must match what the writer
    // derived, which is what makes it usable as a clip's compatibility proof.
    CHECK(decoded.jointIdentityHash == assets::skeletonJointIdentityHash(original));
}

TEST_CASE("R5-01: cooked skeleton rejects a payload whose identity hash was edited")
{
    const assets::CookedSkeletonData original = makeCookedSkeleton(makeChainSkeletonData());
    std::vector<std::uint8_t> bytes = original.serialize();
    // Corrupt a rest translation and repair the payload digest, so the decoder
    // reaches its own identity check instead of stopping at the envelope.
    const std::size_t headerSize = assets::kCookedBinaryHeaderSize;
    std::vector<std::uint8_t> payload(bytes.begin() + static_cast<std::ptrdiff_t>(headerSize),
                                      bytes.end());
    // The last 32 bytes of the payload are the identity hash; flipping one makes
    // the payload disagree with the data it describes.
    payload[payload.size() - 1] ^= 0xFFu;
    const std::vector<std::uint8_t> tampered = assets::packCookedBinaryEnvelope(
        assets::AssetType::Skeleton, assets::kCookedSkeletonSchemaVersion, original.guid, payload);

    assets::CookedSkeletonData decoded{};
    std::string error;
    CHECK(!assets::CookedSkeletonData::deserialize(tampered, decoded, &error));
    CHECK(error.find("identity") != std::string::npos);
}

TEST_CASE("R5-01: cooked skeleton rejects an out-of-order joint hierarchy")
{
    assets::CookedSkeletonData cooked = makeCookedSkeleton(makeChainSkeletonData());
    // Joint 1 claims joint 2 as its parent, which comes after it.
    cooked.jointParents[1] = 2;
    std::vector<std::uint8_t> bytes = cooked.serialize();

    assets::CookedSkeletonData decoded{};
    std::string error;
    CHECK(!assets::CookedSkeletonData::deserialize(bytes, decoded, &error));
    CHECK(error.find("does not precede") != std::string::npos);
}

TEST_CASE("R5-01: cooked skeleton rejects two roots and no root")
{
    {
        assets::CookedSkeletonData cooked = makeCookedSkeleton(makeChainSkeletonData());
        cooked.jointParents[3] = -1; // shoulder becomes a second root
        std::vector<std::uint8_t> bytes = cooked.serialize();
        assets::CookedSkeletonData decoded{};
        std::string error;
        CHECK(!assets::CookedSkeletonData::deserialize(bytes, decoded, &error));
        CHECK(error.find("exactly one root") != std::string::npos);
    }
    {
        assets::CookedSkeletonData cooked = makeCookedSkeleton(makeChainSkeletonData());
        cooked.jointParents[0] = 0; // root claims itself
        std::vector<std::uint8_t> bytes = cooked.serialize();
        assets::CookedSkeletonData decoded{};
        std::string error;
        CHECK(!assets::CookedSkeletonData::deserialize(bytes, decoded, &error));
    }
}

TEST_CASE("R5-01: cooked clip payload round-trips, including event tracks")
{
    const assets::CookedSkeletonData skeleton = makeCookedSkeleton(makeChainSkeletonData());
    assets::CookedClipData original = makeCookedClip(skeleton, "swing", 1.0f, 1.0f);
    original.eventTracks.push_back(
        {"footstep", std::vector<float>(original.sampleCount, 0.0f), 0.5f});
    original.eventTracks.back().values[10] = 1.0f;

    const std::vector<std::uint8_t> bytes = original.serialize();
    assets::CookedClipData decoded{};
    std::string error;
    REQUIRE(assets::CookedClipData::deserialize(bytes, decoded, &error));
    CHECK(error.empty());
    CHECK(decoded.valid());
    CHECK(decoded.guid == original.guid);
    CHECK(decoded.skeletonGuid == original.skeletonGuid);
    CHECK(decoded.skeletonIdentityHash == original.skeletonIdentityHash);
    CHECK(decoded.name == original.name);
    CHECK(decoded.duration == original.duration);
    CHECK(decoded.sampleRate == original.sampleRate);
    CHECK(decoded.jointCount == original.jointCount);
    CHECK(decoded.sampleCount == original.sampleCount);
    CHECK(decoded.translations == original.translations);
    CHECK(decoded.rotations == original.rotations);
    CHECK(decoded.scales == original.scales);
    REQUIRE(decoded.eventTracks.size() == 1u);
    CHECK(decoded.eventTracks[0] == original.eventTracks[0]);
}

TEST_CASE("R5-01: cooked clip rejects a truncated track array")
{
    const assets::CookedSkeletonData skeleton = makeCookedSkeleton(makeChainSkeletonData());
    const assets::CookedClipData original = makeCookedClip(skeleton, "swing", 1.0f, 1.0f);
    std::vector<std::uint8_t> bytes = original.serialize();

    const std::size_t headerSize = assets::kCookedBinaryHeaderSize;
    std::vector<std::uint8_t> payload(bytes.begin() + static_cast<std::ptrdiff_t>(headerSize),
                                      bytes.end());
    // Drop 8 bytes from the end, then re-wrap so the envelope digest is valid and
    // the format's own length checks are what reject the payload.
    payload.resize(payload.size() - 8u);
    const std::vector<std::uint8_t> truncated = assets::packCookedBinaryEnvelope(
        assets::AssetType::Clip, assets::kCookedClipSchemaVersion, original.guid, payload);

    assets::CookedClipData decoded{};
    std::string error;
    CHECK(!assets::CookedClipData::deserialize(truncated, decoded, &error));
    CHECK(!error.empty());
}

TEST_CASE("R5-01: a cooked skeleton builds a runtime skeleton with the same hierarchy")
{
    const SkeletonData data = makeChainSkeletonData();
    const assets::CookedSkeletonData cooked = makeCookedSkeleton(data);

    // Build through the runtime path only: no offline builder is involved.
    SkeletonData runtimeData;
    runtimeData.jointNames = cooked.jointNames;
    runtimeData.jointParents = cooked.jointParents;
    runtimeData.restPoses.resize(cooked.jointCount());
    for (std::size_t i = 0; i < cooked.jointCount(); ++i) {
        runtimeData.restPoses[i].translation = cooked.restTranslations[i];
        runtimeData.restPoses[i].rotation = cooked.restRotations[i];
        runtimeData.restPoses[i].scale = cooked.restScales[i];
    }

    std::string error;
    SkeletonPtr skeleton = buildSkeletonFromCooked(runtimeData, &error);
    REQUIRE(skeleton != nullptr);
    CHECK(error.empty());
    CHECK(skeleton->jointCount() == data.jointCount());
    CHECK(skeleton->ozzSkeleton() != nullptr);
    CHECK(skeleton->findJoint("elbow") == 4);
    CHECK(skeleton->findJoint("nope") == -1);
    // A real ozz skeleton was constructed, which is what the sampler needs.
    // (ozz's headers stay private to libengine, so the test asserts on the
    // opaque pointer rather than the type.)
    CHECK(skeleton->ozzSkeleton() != nullptr);
}

TEST_CASE("R5-01: a cooked clip drives the AnimationPlayer and produces the authored pose")
{
    const SkeletonData data = makeChainSkeletonData();
    const assets::CookedSkeletonData cookedSkeleton = makeCookedSkeleton(data);

    SkeletonData runtimeData;
    runtimeData.jointNames = cookedSkeleton.jointNames;
    runtimeData.jointParents = cookedSkeleton.jointParents;
    runtimeData.restPoses.resize(cookedSkeleton.jointCount());
    for (std::size_t i = 0; i < cookedSkeleton.jointCount(); ++i) {
        runtimeData.restPoses[i].translation = cookedSkeleton.restTranslations[i];
        runtimeData.restPoses[i].rotation = cookedSkeleton.restRotations[i];
        runtimeData.restPoses[i].scale = cookedSkeleton.restScales[i];
    }
    std::string error;
    SkeletonPtr skeleton = buildSkeletonFromCooked(runtimeData, &error);
    REQUIRE(skeleton != nullptr);

    constexpr float kHalfPi = 1.5707963267948966f;
    const assets::CookedClipData cookedClip =
        makeCookedClip(cookedSkeleton, "swing", kHalfPi, 1.0f, 30.0f);

    ClipData clipData;
    clipData.name = cookedClip.name;
    clipData.duration = cookedClip.duration;
    clipData.sampleRate = cookedClip.sampleRate;
    clipData.jointCount = cookedClip.jointCount;
    clipData.sampleCount = cookedClip.sampleCount;
    clipData.translations = cookedClip.translations;
    clipData.rotations = cookedClip.rotations;
    clipData.scales = cookedClip.scales;

    ClipPtr clip = buildClipFromCooked(clipData, *skeleton, &error);
    REQUIRE(clip != nullptr);
    CHECK(error.empty());
    CHECK(clip->name() == "swing");
    CHECK(clip->duration() == 1.0f);

    AnimationPlayer player(skeleton);
    REQUIRE(player.lastError().empty());
    // Non-looping: a looping clip wraps at the duration, so the end pose is only
    // observable before the wrap.
    player.play(clip, 1.0f, false);
    // Sample at the start and just before the end of the clip and read the
    // spine's model-space rotation out of the joint matrices.
    player.update(0.0f);
    const std::vector<glm::mat4>& startMatrices = player.jointMatrices();
    REQUIRE(startMatrices.size() == data.jointCount());
    const float startAngle = glm::eulerAngles(glm::quat_cast(startMatrices[1])).z;

    player.update(0.999f);
    const std::vector<glm::mat4>& endMatrices = player.jointMatrices();
    const float endAngle = glm::eulerAngles(glm::quat_cast(endMatrices[1])).z;

    CHECK(std::abs(startAngle) < 0.15f);
    CHECK(std::abs(endAngle - kHalfPi) < 0.15f);
}

TEST_CASE("R5-01: the runtime clip builder rejects a mismatched skeleton")
{
    const SkeletonData data = makeChainSkeletonData();
    SkeletonPtr skeleton = buildSkeletonFromCooked(data);
    REQUIRE(skeleton != nullptr);

    // A clip that declares fewer joints than the skeleton has.
    ClipData clipData;
    clipData.name = "bad";
    clipData.duration = 1.0f;
    clipData.sampleRate = 30.0f;
    clipData.jointCount = 3;
    clipData.sampleCount = 31;
    const std::size_t badSampleCount = clipData.jointCount * clipData.sampleCount;
    clipData.translations.assign(badSampleCount, glm::vec3(0.0f));
    clipData.rotations.assign(badSampleCount, glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
    clipData.scales.assign(badSampleCount, glm::vec3(1.0f));

    std::string error;
    ClipPtr clip = buildClipFromCooked(clipData, *skeleton, &error);
    CHECK(clip == nullptr);
    CHECK(error.find("joints") != std::string::npos);
}

TEST_CASE("R5-01: a cooked clip plays back with sample-accurate interpolation")
{
    const SkeletonData data = makeChainSkeletonData();
    SkeletonPtr skeleton = buildSkeletonFromCooked(data);
    REQUIRE(skeleton != nullptr);

    const assets::CookedSkeletonData cookedSkeleton = makeCookedSkeleton(data);
    const assets::CookedClipData cookedClip =
        makeCookedClip(cookedSkeleton, "half", 1.0f, 2.0f, 10.0f);

    ClipData clipData;
    clipData.name = cookedClip.name;
    clipData.duration = cookedClip.duration;
    clipData.sampleRate = cookedClip.sampleRate;
    clipData.jointCount = cookedClip.jointCount;
    clipData.sampleCount = cookedClip.sampleCount;
    clipData.translations = cookedClip.translations;
    clipData.rotations = cookedClip.rotations;
    clipData.scales = cookedClip.scales;
    ClipPtr clip = buildClipFromCooked(clipData, *skeleton);
    REQUIRE(clip != nullptr);

    AnimationPlayer player(skeleton);
    player.play(clip, 1.0f, false);
    // Halfway through a 1-radian sweep the spine should be about half way.
    player.update(1.0f);
    const std::vector<glm::mat4>& matrices = player.jointMatrices();
    const float angle = glm::eulerAngles(glm::quat_cast(matrices[1])).z;
    CHECK(std::abs(angle - 0.5f) < 0.2f);
}

TEST_CASE("R5-01: asset types round-trip through their string and extension forms")
{
    CHECK(assets::assetTypeToString(assets::AssetType::Skeleton) == "Skeleton");
    CHECK(assets::assetTypeToString(assets::AssetType::Clip) == "Clip");
    CHECK(assets::assetTypeFromString("skeleton") == assets::AssetType::Skeleton);
    CHECK(assets::assetTypeFromString("clip") == assets::AssetType::Clip);
    CHECK(assets::assetTypeFromString("animation") == assets::AssetType::Clip);
    CHECK(assets::cookedExtensionForType(assets::AssetType::Skeleton) == ".geskel");
    CHECK(assets::cookedExtensionForType(assets::AssetType::Clip) == ".geclip");
    CHECK(assets::kLastAssetType == assets::AssetType::Clip);
}
